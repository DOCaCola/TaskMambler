# Task Mambler

Task Mambler is a native Windows task manager built on the Direct Component Library (DCL). It runs as a single executable.

## Building

The build needs Visual Studio 2026 with the x64 MSVC toolset, CMake 4.2 or later, Git and Python 3.12 or later. The first configure downloads the pinned [DCL](https://github.com/DOCaCola/DCL) source from GitHub and DCL's WebView2 SDK from NuGet.

```
cmake --preset msvc-x64
cmake --build --preset msvc-release
```

The first build takes several minutes because it compiles DCL. The `msvc-debug` build preset builds the Debug configuration. The executable is written to `build/msvc-x64/bin/<configuration>/TaskMambler.exe`.

To build with a local copy of DCL, configure with `-DFETCHCONTENT_SOURCE_DIR_DCL=C:/path/to/DCL`. The matching form designer is built with `cmake --build build/msvc-x64/_deps/dcl-build --config Release --target dcl_designer`.

### Optional x64 installer

Packaging requires Inno Setup 7.1.1 or later. Install the x64 edition with
`winget install --id JRSoftware.InnoSetup.7 -e -s winget --architecture x64`.
Run `cmake --preset msvc-x64` and then
`cmake --build --preset msvc-release --target task_mambler_setup`. The installer is written to
`build/msvc-x64/setup/Release`. For a nonstandard Inno Setup location, pass
`-DINNO_SETUP_7_COMPILER="C:/path/to/ISCC.exe"` when configuring.

Setup installs Task Mambler in Program Files for all users and adds a Start menu shortcut.
Installation leaves the default Task Manager unchanged. Uninstall through Windows Settings
under Installed apps. Personal preferences are kept.

### Deploy a tested build on this PC

After testing the Release build, run these commands from the repository root with
PowerShell 7.3 or later and the Inno Setup installation above.

```powershell
pwsh -File tools/deploy.ps1 -WhatIf
pwsh -File tools/deploy.ps1
```

The first command shows the selected executable, SHA-256 hash and destination.
Running the second command approves the current `build/msvc-x64/bin/Release/TaskMambler.exe`.
To select another configured build directory, add `-BuildDir "build/my-build"` to both commands.

The script packages that executable without rebuilding or running tests. Setup requests
administrator access to install or update `C:\Program Files\Task Mambler`. During deployment,
Setup asks Windows Restart Manager to close the running installed copy before replacing it.
The interactive installer prompts before closing it. Task Mambler stays closed after the update.
The script checks that the installed executable has the same SHA-256 hash as the tested build.

## Running

Without options, Task Mambler shows live data using the saved preferences. In the full view, choose **File → Restart as administrator** to reopen Task Mambler with administrator rights. This command appears only when Task Mambler runs without those rights. Canceling the Windows prompt keeps the current window open.

The following switches select a launch mode.

| Switch | Result |
| --- | --- |
| `/Startup`, `-startup`, `--startup` | Open Startup in the new or running window. |
| `-lm`, `--low-memory` | Open memory recovery with the largest private working sets first. |
| `-mp`, `--memory-pressure` | Open memory recovery with the largest private commit charges first. |

Recovery runs alongside the normal window. Both recovery switches use the same always-on-top, icon-free process grid. A second recovery launch restores it and selects the requested memory measure. Click a heading to sort. End task asks for confirmation. Recovery does not read or save preferences.

At launch, Task Mambler checks how much additional memory Windows can commit. Below 46 MiB it opens low-memory recovery automatically, even for `/Startup`. This check runs once. It leaves existing windows alone. Sample runs, trend benchmarks and explicit recovery modes keep their requested behavior.

Windows launch identifiers `/0` through `/11` and the classic interface request (`-d`, `/d`, `--disable-xaml`) are accepted. The original command can be `taskmgr` or `taskmgr.exe`, with or without a directory. Only Task Manager switches may follow it. For example, `TaskMambler.exe "C:\Windows\System32\taskmgr.exe" /7 /Startup` opens Startup.

Additional Task Mambler options

- `--settings <path>` selects another settings file. In recovery it only identifies a separate instance.
- `--sample` uses generated data. `--sample-seed <number>` and `--sample-processes <number>` imply this option. The defaults are seed 1 and 250 processes.
- `--measure` logs first paint, refresh times and resource usage to standard output in a separate instance. Live runs include elapsed times by stage for the snapshot worker, hardware worker and UI thread.
- `--measure-seconds <number>` measures and closes after the given number of seconds.
- `--measure-trend` also times a trend graph repaint. Recovery has no trend graphs and requires live data, so it accepts neither this option nor sample options.

The Processes page groups processes into Apps, Background processes and Windows processes while View → Group by type is on. A row covers an app with all of its child processes and expands to its windows and processes through the arrow, Right and Left, or View → Expand all and Collapse all. Clicking a column header sorts by it, dragging a header edge resizes the column, and right-clicking the header shows or hides columns. End task, the Delete key and the row context menu end the selected app or process. Ctrl+C copies the selected row.

Settings are stored in `%LOCALAPPDATA%\TaskMambler\settings.json`.

### Default Task Manager

Open **Options → Preferences → Advanced** to see the current default. Choose **Make Task Mambler the default…** to have Ctrl+Shift+Esc open this copy of Task Mambler. Choose **Restore Windows Task Manager…** to switch back to Windows Task Manager. Both actions request administrator approval and confirmation, then take effect immediately for all users. Cancel and Reset all settings do not undo them.

Use a copy in a folder only administrators can modify, such as Program Files. If another app or copy is the default, restore Windows Task Manager from that app first.

When you uninstall, the uninstaller automatically restores Windows Task Manager if the registration matches the installed executable. It leaves other programs and other copies alone. If the check or restoration fails, the uninstaller stops before deleting files. For a portable copy, restore the default before moving or deleting it.

### Always start as administrator

Turn on **Options → Preferences → Advanced → Always start as administrator** to open Task Mambler with administrator rights without a Windows prompt at each start. The option is off by default and independent of the default Task Manager. Windows asks for approval once, when you turn it on or off. The change applies to later starts. After you turn the option on in a window without administrator rights, Task Mambler offers to restart now. **Later** leaves the window as it is. Cancel and Reset all settings do not undo it.

The option applies to your account only and needs an administrator account that uses User Account Control. It also needs a copy in Program Files that your account cannot change without approval, such as the installed one. While it is on, any program you run can open Task Mambler with administrator rights too.

Task Mambler adds a scheduled task that has no schedule and runs only when you start Task Mambler. The task accepts a request for the normal window or the Startup page and the startup key combinations, and nothing else. If a window is already open, a new start shows that window with the rights it has. If the task cannot open Task Mambler, you can continue without administrator rights.

Recovery, sample and measurement runs and runs with `--settings` keep the rights they were started with. Updating the installed copy keeps the option. Uninstalling removes the tasks of all accounts that open the installed copy. If that fails, the uninstaller stops before deleting files.

## License

Task Mambler is licensed under the [Mozilla Public License 2.0](LICENSE).

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.

This notice applies to every file in this repository except those in `third_party`, which keep their own licenses. That folder contains [nlohmann/json](third_party/nlohmann_json/LICENSE.MIT) (MIT).

The executable also contains code from other projects. Their licenses and the address of the DCL source are in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). Setup installs that file and the license next to the executable.
