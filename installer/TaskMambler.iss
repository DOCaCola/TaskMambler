; Built by the task_mambler_setup target. Keep the uninstaller self-contained:
; a registered executable may already be missing when the user removes the app.
#if Ver < EncodeVer(7, 1, 1)
  #error Task Mambler requires Inno Setup 7.1.1 or later.
#endif

[Setup]
AppId=TaskMambler
AppName=Task Mambler
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}.0
SetupArchitecture=x64
ArchitecturesAllowed=x64os
PrivilegesRequired=admin
DefaultDirName={commonpf64}\Task Mambler
DisableDirPage=yes
DisableProgramGroupPage=yes
CloseApplications=yes
CloseApplicationsFilter=TaskMambler.exe
RestartApplications=no
WizardStyle=modern
UninstallDisplayIcon={app}\TaskMambler.exe
SetupIconFile=..\resources\icons\task-mambler-setup.ico
OutputBaseFilename=TaskMambler-{#AppVersion}-x64-Setup
Compression=lzma2
SolidCompression=yes

[Files]
Source: "{#AppBinary}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\THIRD-PARTY-NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{commonprograms}\Task Mambler"; Filename: "{app}\TaskMambler.exe"

[Code]
const
  TaskManagerKey = 'SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\taskmgr.exe';

function CreateTransaction(Attributes, UnitOfWork: NativeUInt; Options, IsolationLevel,
  IsolationFlags, Timeout: DWORD; Description: NativeUInt): THandle;
  external 'CreateTransaction@ktmw32.dll stdcall uninstallonly';
function CommitTransaction(Transaction: THandle): BOOL;
  external 'CommitTransaction@ktmw32.dll stdcall uninstallonly';
function CloseHandle(Handle: THandle): BOOL;
  external 'CloseHandle@kernel32.dll stdcall uninstallonly';
function OpenKey(Root: HKEY; Path: String; Options, Access: DWORD;
  var Key: HKEY; Transaction: THandle; Reserved: NativeUInt): LongWord;
  external 'RegOpenKeyTransactedW@advapi32.dll stdcall uninstallonly';

#include "RestoreDefault.iss"
#include "AdministratorStart.iss"

function RestoreBeforeUninstall: LongWord;
var
  Transaction: THandle;
  Key: HKEY;
begin
  Transaction := CreateTransaction(0, 0, 0, 0, 0, 0, 0);
  if Transaction = THandle(-1) then begin
    Result := DLLGetLastError;
    exit;
  end;
  try
    { KEY_QUERY_VALUE and KEY_SET_VALUE. Never create a key. }
    Result := OpenKey(HKLM, TaskManagerKey, 0, $3, Key, Transaction, 0);
    if Result = 2 then begin
      Result := 0;
      exit;
    end;
    if Result <> 0 then exit;
    try
      Result := RestoreIfOwned(Key, ExpandConstant('{app}\TaskMambler.exe'));
      if Result = 0 then
        if not CommitTransaction(Transaction) then Result := DLLGetLastError;
    finally
      CloseKey(Key);
    end;
  finally
    CloseHandle(Transaction);
  end;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Error: LongWord;
begin
  if Step <> usUninstall then exit;
  try
    RemoveAdministratorStarts(ExpandConstant('{app}\TaskMambler.exe'));
  except
    SuppressibleMsgBox('Could not remove Always start as administrator.' + #13#10 +
      GetExceptionMessage + #13#10#13#10 +
      'Task Mambler has not been removed.', mbError, MB_OK, IDOK);
    Abort;
  end;
  Error := RestoreBeforeUninstall;
  if Error <> 0 then begin
    SuppressibleMsgBox('Could not verify or restore the default Task Manager.' + #13#10 +
      SysErrorMessage(Error) + #13#10#13#10 +
      'Task Mambler has not been removed.', mbError, MB_OK, IDOK);
    Abort;
  end;
end;
