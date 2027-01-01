// Match the registration in src/system/administrator_start.cpp. Every task has a
// value here, which is written before the task and removed after it.
const
  AdministratorStartKey = 'SOFTWARE\TaskMambler\AdministratorStart';
  AdministratorStartTask = 'Task Mambler administrator start ';

function IsOwnAction(Task: Variant; Executable: String): Boolean;
var
  Actions: Variant;
begin
  Result := False;
  Actions := Task.Definition.Actions;
  if Actions.Count <> 1 then exit;
  try
    Result := CompareText(RemoveQuotes(Actions.Item(1).Path), Executable) = 0;
  except
    { Only an action that starts a program has a path. }
  end;
end;

{ Removes the tasks of all accounts that open this executable. Raises an exception
  when Task Scheduler cannot be read or changed. }
procedure RemoveAdministratorStarts(Executable: String);
var
  Accounts: TArrayOfString;
  Service, Folder, Tasks: Variant;
  Path: String;
  Account, Index: Integer;
begin
  if not RegKeyExists(HKLM, AdministratorStartKey) then exit;
  if not RegGetValueNames(HKLM, AdministratorStartKey, Accounts) then
    RaiseException('The administrator start registration could not be read.');
  for Account := 0 to GetArrayLength(Accounts) - 1 do begin
    if not RegQueryStringValue(HKLM, AdministratorStartKey, Accounts[Account], Path) then
      RaiseException('The administrator start registration could not be read.');
    if CompareText(Path, Executable) <> 0 then continue;
    if VarIsEmpty(Service) then begin
      Service := CreateOleObject('Schedule.Service');
      Service.Connect;
      Folder := Service.GetFolder('\');
    end;
    Tasks := Folder.GetTasks(1);
    for Index := Tasks.Count downto 1 do
      if CompareText(Tasks.Item(Index).Name, AdministratorStartTask + Accounts[Account]) = 0 then
        if IsOwnAction(Tasks.Item(Index), Executable) then
          Folder.DeleteTask(AdministratorStartTask + Accounts[Account], 0);
    if not RegDeleteValue(HKLM, AdministratorStartKey, Accounts[Account]) then
      RaiseException('The administrator start registration could not be removed.');
  end;
  RegDeleteKeyIfEmpty(HKLM, AdministratorStartKey);
  RegDeleteKeyIfEmpty(HKLM, 'SOFTWARE\TaskMambler');
end;
