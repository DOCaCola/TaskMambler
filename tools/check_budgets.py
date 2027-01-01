"""Checks the resource budgets against a Release build.

Every scenario runs the executable on the sample source with its own settings file
in a temporary folder and reads the figures that --measure writes to standard output.
"""

import argparse
import json
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

# The run lasts longer than the 60 second history, because painting costs grow with
# the number of samples. Refreshes after the history is full give the steady state.
LONG_RUN_SECONDS = 75
STEADY_FROM_SEQUENCE = 60
FIRST_PAINT_RUNS = 5
MINIMIZED_RUN_SECONDS = 10

FIRST_PAINT_ABOVE_FLOOR_MS = 60
PRIVATE_KB = 12 * 1024
PRIVATE_WORKING_SET_KB = 12 * 1024
GDI_OBJECTS = 150
USER_OBJECTS = 120
PROCESSES_UI_MS = 2
PERFORMANCE_UI_MS = 3
DETAILS_UI_MS = 6
DETAILS_PROCESS_COUNT = 2000

SW_SHOWMINNOACTIVE = 7


def parse_fields(line):
    """Turns 'refresh sequence=1 page=processes ...' into a dictionary of its fields."""
    return dict(field.split("=", 1) for field in line.split()[1:])


class Run:
    def __init__(self, output):
        self.first_paint_ms = None
        self.trend_repaint_ms = None
        self.refreshes = []
        for line in output.splitlines():
            if line.startswith("first_paint "):
                self.first_paint_ms = float(parse_fields(line)["ms"])
            elif line.startswith("trend_repaint "):
                self.trend_repaint_ms = float(parse_fields(line)["ms"])
            elif line.startswith("refresh "):
                self.refreshes.append(parse_fields(line))

    def steady_ui_ms(self):
        return statistics.median(
            float(refresh["ui_ms"])
            for refresh in self.refreshes
            if int(refresh["sequence"]) > STEADY_FROM_SEQUENCE and refresh["applied"] == "1"
        )

    def maximum(self, field):
        return max(int(refresh[field]) for refresh in self.refreshes)

    def last(self, field):
        return int(self.refreshes[-1][field])


class Checker:
    def __init__(self, executable, floor, folder):
        self.executable = executable
        self.floor = floor
        self.folder = folder
        self.failures = 0
        self.defaults = self.create_default_settings()

    def create_default_settings(self):
        path = self.folder / "defaults.json"
        self.run_executable(path, 1, [])
        return json.loads(path.read_text(encoding="utf-8"))

    # The scenarios name their theme, because the default follows the Windows app setting.
    def settings(self, name, page, cpu_graph="overall", smooth_graphs=True, theme="light"):
        settings = json.loads(json.dumps(self.defaults))
        settings["lastPage"] = page
        settings["defaultPage"] = None
        settings["updateSpeed"] = "normal"
        settings["compactView"] = False
        settings["fullWindow"] = None
        settings["smoothGraphs"] = smooth_graphs
        settings["appTheme"] = theme
        settings["performance"]["cpuGraph"] = cpu_graph
        path = self.folder / f"{name}.json"
        path.write_text(json.dumps(settings, indent=2), encoding="utf-8")
        return path

    def run_executable(self, settings_path, seconds, arguments, minimized=False):
        startup = subprocess.STARTUPINFO()
        if minimized:
            startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = SW_SHOWMINNOACTIVE
        command = [str(self.executable), "--sample", "--settings", str(settings_path),
                   "--measure-seconds", str(seconds), *arguments]
        result = subprocess.run(command, capture_output=True, text=True, startupinfo=startup,
                                timeout=seconds + 60)
        if result.returncode != 0 or result.stderr:
            raise RuntimeError(f"{' '.join(command)} ended with {result.returncode}: {result.stderr.strip()}")
        return Run(result.stdout)

    def check(self, measure, value, budget, unit):
        passed = value <= budget
        self.failures += 0 if passed else 1
        print(f"{'ok  ' if passed else 'FAIL'} {measure}: {value:g} {unit} (budget {budget:g} {unit})", flush=True)

    def report(self, measure, value, unit):
        print(f"     {measure}: {value:g} {unit}", flush=True)

    def floor_first_paint_ms(self):
        result = subprocess.run([str(self.floor)], capture_output=True, text=True, timeout=60, check=True)
        return Run(result.stdout).first_paint_ms

    def check_first_paint(self):
        path = self.settings("first-paint", "processes")
        self.run_executable(path, 1, [])
        self.floor_first_paint_ms()
        # The runs alternate, so changing machine load affects both medians alike.
        times, floor_times = [], []
        for _ in range(FIRST_PAINT_RUNS):
            times.append(self.run_executable(path, 1, []).first_paint_ms)
            floor_times.append(self.floor_first_paint_ms())
        median, floor_median = statistics.median(times), statistics.median(floor_times)
        self.report("Start to first painted frame, warm, median", median, "ms")
        self.report("Same for a plain window with menu bar and tab strip (floor), median", floor_median, "ms")
        self.check("Start to first painted frame above the floor", round(median - floor_median, 1),
                   FIRST_PAINT_ABOVE_FLOOR_MS, "ms")

    def check_objects(self, page, run):
        self.check(f"GDI objects on {page}", run.maximum("gdi"), GDI_OBJECTS, "")
        self.check(f"USER objects on {page}", run.maximum("user"), USER_OBJECTS, "")

    def check_processes(self):
        run = self.run_executable(self.settings("processes", "processes"), LONG_RUN_SECONDS, [])
        self.check("Private bytes on Processes", run.last("private_kb"), PRIVATE_KB, "KB")
        self.check("Private working set on Processes", run.last("private_working_set_kb"), PRIVATE_WORKING_SET_KB,
                   "KB")
        self.report("Working set on Processes, with shared system pages", run.last("working_set_kb"), "KB")
        self.check_objects("Processes", run)
        self.check("UI thread time per refresh on Processes", run.steady_ui_ms(), PROCESSES_UI_MS, "ms")

    # Dark mode composes the heat fills and the cell dividers over each row.
    def check_processes_dark(self):
        run = self.run_executable(self.settings("processes-dark", "processes", theme="dark"), LONG_RUN_SECONDS, [])
        self.check("UI thread time per refresh on Processes in dark mode", run.steady_ui_ms(), PROCESSES_UI_MS,
                   "ms")

    def check_performance(self):
        path = self.settings("performance", "performance", cpu_graph="logicalProcessors")
        run = self.run_executable(path, LONG_RUN_SECONDS, [])
        self.check_objects("Performance", run)
        self.check("UI thread time per refresh on Performance with logical processor graphs",
                   run.steady_ui_ms(), PERFORMANCE_UI_MS, "ms")

    def check_details(self):
        arguments = ["--sample-processes", str(DETAILS_PROCESS_COUNT)]
        run = self.run_executable(self.settings("details", "details"), LONG_RUN_SECONDS, arguments)
        self.check_objects("Details", run)
        self.check(f"UI thread time per refresh on Details with {DETAILS_PROCESS_COUNT} processes",
                   run.steady_ui_ms(), DETAILS_UI_MS, "ms")

    def check_minimized(self):
        path = self.settings("minimized", "processes")
        run = self.run_executable(path, MINIMIZED_RUN_SECONDS, [], minimized=True)
        applied = sum(refresh["applied"] == "1" for refresh in run.refreshes)
        self.check(f"Refreshes applied while minimized (of {len(run.refreshes)})", applied, 0, "")

    # DCL runs no timing tests, so its trend renderer is timed here, in runs of their own so the
    # extra paints stay out of the budget runs.
    def report_trend_repaint(self):
        for name, smooth_graphs in (("antialiased", True), ("aliased", False)):
            path = self.settings(f"trend-{name}", "processes", smooth_graphs=smooth_graphs)
            run = self.run_executable(path, 1, ["--measure-trend"])
            self.report(f"Repaint of a 1000 x 400 trend graph with 60 samples and 2 series, {name}",
                        run.trend_repaint_ms, "ms")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="the Release build of TaskMambler.exe")
    parser.add_argument("--floor", type=Path, required=True, help="the Release build of first_paint_floor.exe")
    arguments = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="task-mambler-budgets-") as folder:
        checker = Checker(arguments.executable, arguments.floor, Path(folder))
        checker.check_first_paint()
        checker.check_minimized()
        checker.check_processes()
        checker.check_processes_dark()
        checker.check_performance()
        checker.check_details()
        checker.report_trend_repaint()
    return 1 if checker.failures else 0


if __name__ == "__main__":
    sys.exit(main())
