// Match the ownership rules in src/system/task_manager.cpp. Read the raw
// command so an embedded null or an expandable string cannot acquire ownership.
function QueryText(Key: HKEY; Name: String; Reserved: NativeUInt;
  var Kind: LongWord; Data: String; var Size: LongWord): LongWord;
  external 'RegQueryValueExW@advapi32.dll stdcall uninstallonly';
function QueryNumber(Key: HKEY; Name: String; Reserved: NativeUInt;
  var Kind, Data, Size: LongWord): LongWord;
  external 'RegQueryValueExW@advapi32.dll stdcall uninstallonly';
function CompareOrdinal(Left: String; LeftLength: Integer; Right: String;
  RightLength: Integer; IgnoreCase: BOOL): Integer;
  external 'CompareStringOrdinal@kernel32.dll stdcall uninstallonly';
function DeleteValue(Key: HKEY; Name: String): LongWord;
  external 'RegDeleteValueW@advapi32.dll stdcall uninstallonly';
function CloseKey(Key: HKEY): LongWord;
  external 'RegCloseKey@advapi32.dll stdcall uninstallonly';

function RestoreIfOwned(Key: HKEY; Executable: String): LongWord;
var
  Command: String;
  Size, Kind, Filter: LongWord;
begin
  SetLength(Command, 32768);
  Size := Length(Command) * 2;
  Result := QueryText(Key, 'Debugger', 0, Kind, Command, Size);
  if Result = 2 then begin
    Result := 0;
    exit;
  end;
  if Result <> 0 then exit;
  if (Kind <> 1) or (Size mod 2 <> 0) then begin
    Result := 13; { ERROR_INVALID_DATA }
    exit;
  end;
  SetLength(Command, Size div 2);
  if (Length(Command) > 0) and (Command[Length(Command)] = #0) then
    SetLength(Command, Length(Command) - 1);
  if Pos(#0, Command) <> 0 then begin
    Result := 13;
    exit;
  end;
  if (Length(Command) >= 2) and (Command[1] = '"') and
     (Command[Length(Command)] = '"') then
    Command := Copy(Command, 2, Length(Command) - 2);
  if Length(Command) <> Length(Executable) then exit;
  if CompareOrdinal(Command, Length(Command), Executable, Length(Executable), True) <> 2 then exit;

  { A filtered configuration cannot be attributed to this installation. }
  Size := 4;
  Result := QueryNumber(Key, 'UseFilter', 0, Kind, Filter, Size);
  if Result = 0 then begin
    if (Kind <> 4) or (Size <> 4) or (Filter <> 0) then begin
      Result := 13;
      exit;
    end;
  end else if Result <> 2 then exit;
  Result := DeleteValue(Key, 'Debugger');
end;
