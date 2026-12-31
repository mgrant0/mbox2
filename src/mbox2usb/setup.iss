; The installer for users: build-full\package\Mbox2-Setup-VERSION-ARCH.exe, made by package.ps1 with Inno Setup 6.7 or later.
;   1. Installs what is missing, with winget: usbipd-win (it brings VirtualBox's signed USB driver) and usbip-win2 0.9.8.1 (a signed
;      virtual USB port).
;   2. Puts the VirtualBox USB driver on the Mbox 2. Windows ties that to the USB socket, so a task with system rights does the same
;      in another one when the program asks for it.
;   3. Installs the program and has Task Scheduler start it at every sign-in, without administrator rights. Another task runs for
;      a moment, with system rights, when Windows starts: Windows loads the USB driver too early then, and this starts it again.
;   4. Registers the ASIO driver "Mbox 2", for 64-bit and 32-bit programs.
; Nothing is written to the Mbox 2. Uninstalling undoes all of it, and offers to remove a helper only if this installed it and
; nothing else is seen using it.
#if !Defined(Version) || !Defined(FileVersion) || !Defined(Arch) || !Defined(Stage)
  #error Use package.ps1
#endif

[Setup]
AppId={{7B0C3A52-5E0B-4C62-9C43-5D1B0B8E2A17}
AppName=Mbox 2 open source driver
AppVersion={#Version}
AppVerName=Mbox 2 open source driver {#Version}
AppPublisher=mbox2 project
AppPublisherURL=https://github.com/mgrant0/mbox2
AppSupportURL=https://github.com/mgrant0/mbox2/blob/main/docs/mbox2-full/USING.md
VersionInfoVersion={#FileVersion}
VersionInfoDescription=Setup for the full-size Digidesign Mbox 2
LicenseFile={#Stage}\LICENSE.txt
InfoBeforeFile=setup-info.txt
OutputDir={#Stage}\..
OutputBaseFilename=Mbox2-Setup-{#Version}-{#Arch}
#if Arch == "arm64"
MinVersion=10.0.22000
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
#else
; Windows 10 1903, which usbip-win2 needs.
MinVersion=10.0.18362
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
#endif
PrivilegesRequired=admin
DefaultDirName={autopf}\Mbox2Usb
DisableDirPage=yes
DisableProgramGroupPage=yes
UninstallDisplayName=Mbox 2 open source driver
UninstallDisplayIcon={app}\mbox2usbw.exe
SetupIconFile=mbox2.ico
WizardStyle=modern
; A music program may have the old ASIO driver loaded. It is renamed below instead: closing the program could lose work.
CloseApplications=no
; The log and the ASIO settings are the user's own.
UsedUserAreasWarning=no

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete

[InstallDelete]
Type: files; Name: "{app}\uninstall.ps1"

[Registry]
Root: HKLM; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}"; ValueType: string; ValueData: "Mbox 2"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}\InprocServer32"; ValueType: string; ValueData: "{app}\mbox2fullasio.dll"
Root: HKLM; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Apartment"
Root: HKLM; Subkey: "SOFTWARE\ASIO\Mbox 2"; ValueType: string; ValueName: "CLSID"; ValueData: "{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\ASIO\Mbox 2"; ValueType: string; ValueName: "Description"; ValueData: "Mbox 2"
; For 32-bit music programs.
Root: HKLM32; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}"; ValueType: string; ValueData: "Mbox 2"; Flags: uninsdeletekey
Root: HKLM32; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}\InprocServer32"; ValueType: string; ValueData: "{app}\mbox2fullasio_x86.dll"
Root: HKLM32; Subkey: "SOFTWARE\Classes\CLSID\{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Apartment"
Root: HKLM32; Subkey: "SOFTWARE\ASIO\Mbox 2"; ValueType: string; ValueName: "CLSID"; ValueData: "{{CE6E138C-8C4C-4AD4-A919-7CC67495C824}"; Flags: uninsdeletekey
Root: HKLM32; Subkey: "SOFTWARE\ASIO\Mbox 2"; ValueType: string; ValueName: "Description"; ValueData: "Mbox 2"

[UninstallDelete]
Type: files; Name: "{app}\*.old"
Type: filesandordirs; Name: "{localappdata}\Mbox2Usb"

[Code]
const
  TaskName = 'Mbox 2 Open Driver';
  RepairName = 'Mbox 2 Open Driver startup';
  SocketName = 'Mbox 2 Open Driver socket';  { auto.cpp starts it by this name }
  SettingsKey = 'SOFTWARE\Mbox2Usb';  { which helper programs were installed here, and SharedBefore }
  UsbipdId = 'dorssel.usbipd-win';
  UsbipId = 'vadimgrn.usbip-win2';
  SharedBefore = 'SharedBefore';  { how usbipd shared the Mbox 2 before the first installation: 0 not, 1 yes, 2 forced }

var
  NoMbox: Boolean;  { installing without it }
  Updating, Stopped, Installed: Boolean;  { there was a version before; its program was stopped; the files are in place }
  OldDlls: String;  { the end of the names the last version's drivers have meanwhile }

function Usbipd: String;
begin
  Result := ExpandConstant('{autopf}\usbipd-win\usbipd.exe');
end;

function Usbip: String;
begin
  Result := ExpandConstant('{autopf}\USBip\usbip.exe');
end;

{ The exit code, or -1. }
function Run(const FileName, Params: String): Integer;
begin
  Log('Running ' + FileName + ' ' + Params);
  if not Exec(FileName, Params, '', SW_HIDE, ewWaitUntilTerminated, Result) then Result := -1;
  Log('Exit code ' + IntToStr(Result));
end;

function Output(const FileName, Params: String; var Text: String): Boolean;
var
  Captured: TExecOutput;
  Code: Integer;
begin
  Text := '';
  Result := False;
  try
    Result := ExecAndCaptureOutput(FileName, Params, '', SW_HIDE, ewWaitUntilTerminated, Code, Captured) and (Code = 0);
    Text := StringJoin(#10, Captured.StdOut);
  except
    Log(GetExceptionMessage);
  end;
end;

function Schtasks(const Params: String): Integer;
begin
  Result := Run(ExpandConstant('{sys}\schtasks.exe'), Params);
end;

{ In a visible window: winget shows progress, and asks about terms there. }
function InstallTool(const Id, Version, FileName, Page: String): String;
var
  Params: String;
  Code: Integer;
begin
  Result := '';
  Params := '/c winget install --exact --id ' + Id;
  if Version <> '' then Params := Params + ' --version ' + Version;
  if not Exec(ExpandConstant('{cmd}'), Params, '', SW_SHOW, ewWaitUntilTerminated, Code) then Code := -1;
  Log(Id + ': winget exit code ' + IntToStr(Code));
  if FileExists(FileName) then
    RegWriteDWordValue(HKLM, SettingsKey, Id, 1)
  else
    Result := Id + ' could not be installed. Install it from ' + Page + ', then run this again.';
end;

function InstallHelpers: String;
var
  Text: String;
  Found, Needed: Int64;
begin
  Result := '';
  if not FileExists(Usbipd) then
    Result := InstallTool(UsbipdId, '', Usbipd, 'https://github.com/dorssel/usbipd-win/releases');
  if Result <> '' then exit;
  if not FileExists(Usbip) then begin
    Result := InstallTool(UsbipId, '0.9.8.1', Usbip, 'https://github.com/vadimgrn/usbip-win2/releases');
    exit;
  end;
  { Older versions can corrupt memory and crash Windows. }
  if not Output(Usbip, '--version', Text) or not StrToVersion(Trim(Text), Found) or not StrToVersion('0.9.8.1', Needed) then
    Result := 'The version of usbip-win2 could not be read. Uninstall it in Windows'' settings, restart, then run this again.'
  else if ComparePackedVersion(Found, Needed) < 0 then
    Result := 'usbip-win2 ' + Trim(Text) + ' is installed; it can crash Windows. Uninstall it in Windows'' settings, restart, then run this again.';
end;

{ Only looks: the driver is set up at the end, or whenever the Mbox 2 is plugged in. }
function LookForMbox(const Exe: String): String;
var
  Status: Integer;
  Text: String;
begin
  Result := '';
  repeat
    Status := Run(Exe, '--driver-status');  { auto.h }
    if (Status = 0) or (Status = 2) then exit;
    case Status of
      3: Text := 'Another Digidesign or Avid device is connected, but not a full-size Mbox 2. This driver doesn''t work with the Mini, the Micro, the Pro or other models.';
      4: Text := 'Windows sees a USB device that doesn''t answer properly. If that is the Mbox 2, try another cable, and plug it straight into the PC, without a hub.';
    else
      Text := 'Plug the Mbox 2 straight into the PC, without a hub. If it is plugged in already, try another USB port and another cable.';
    end;
    case SuppressibleTaskDialogMsgBox('Windows doesn''t see a full-size Mbox 2', Text + #13#10#13#10'You can also install now and plug it in later.',
        mbInformation, MB_YESNOCANCEL, ['&Look again', '&Install without it'], 0, IDNO) of
      IDNO: begin
        NoMbox := True;
        exit;
      end;
      IDCANCEL: begin
        Result := 'Nothing was installed for the Mbox 2. You can run this again at any time.';
        exit;
      end;
    end;
  until False;
end;

{ Somebody may have shared the Mbox 2 with usbipd before, for WSL for example. Uninstalling gives that back. }
procedure RememberSharing;
var
  Text: String;
  Lines: TArrayOfString;
  I, Before: Integer;
begin
  if RegValueExists(HKLM, SettingsKey, SharedBefore) then exit;
  Before := 0;
  if not Updating and Output(Usbipd, 'list', Text) then begin
    Lines := StringSplit(Text, [#10], stExcludeEmpty);
    for I := 0 to GetArrayLength(Lines) - 1 do
      if Pos('0dba:3000', Lines[I]) > 0 then begin
        if Pos('(forced)', Lines[I]) > 0 then Before := 2
        else if (Pos('Not shared', Lines[I]) = 0) and ((Pos('Shared', Lines[I]) > 0) or (Pos('Attached', Lines[I]) > 0)) then Before := 1;
      end;
  end;
  RegWriteDWordValue(HKLM, SettingsKey, SharedBefore, Before);
end;

{ Before anything is copied, so a problem here leaves no half installation. }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Exe, Dll, Old: String;
  Kinds: TArrayOfString;
  I: Integer;
begin
  Updating := FileExists(ExpandConstant('{app}\mbox2usbw.exe'));
  WizardForm.PreparingLabel.Caption := 'Setting up the helper programs and the USB driver...';
  WizardForm.PreparingLabel.Visible := True;
  WizardForm.Refresh;
  ExtractTemporaryFile('mbox2usbw.exe');
  Exe := ExpandConstant('{tmp}\mbox2usbw.exe');
  Result := InstallHelpers;
  if Result <> '' then exit;
  if Run(Exe, '--stop') <> 0 then begin
    Result := 'The Mbox 2 program that is running now did not stop. Restart Windows and run this again.';
    exit;
  end;
  Stopped := True;
  Result := LookForMbox(Exe);
  if Result <> '' then exit;
  Old := GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  OldDlls := Old;
  Kinds := ['', '_x86', '_x64', '_arm64'];
  for I := 0 to GetArrayLength(Kinds) - 1 do begin
    Dll := ExpandConstant('{app}\mbox2fullasio') + Kinds[I];
    if FileExists(Dll + '.dll') then RenameFile(Dll + '.dll', Dll + Old);
  end;
end;

{ Without a trigger the task only runs when asked, and every user may ask. That is harmless: it always does the same one thing. }
function CreateTask(const Name, Text, Trigger, Principal, Arguments, Settings: String): Boolean;
var
  FileName, Triggers, Access: String;
begin
  FileName := ExpandConstant('{tmp}\task.xml');
  if Trigger <> '' then
    Triggers := '<' + Trigger + '><Enabled>true</Enabled></' + Trigger + '>'
  else
    Access := '<SecurityDescriptor>D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;BU)</SecurityDescriptor>';
  { Priority 4 is the normal one; Task Scheduler's default is below that. }
  Result := SaveStringToFile(FileName,
    '<?xml version="1.0"?><Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">' +
    '<RegistrationInfo><Description>' + Text + '</Description>' + Access + '</RegistrationInfo>' +
    '<Triggers>' + Triggers + '</Triggers>' +
    '<Principals><Principal id="Author">' + Principal + '</Principal></Principals>' +
    '<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>' +
    '<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>' + Settings + '<Priority>4</Priority></Settings>' +
    '<Actions Context="Author"><Exec><Command>' + ExpandConstant('{app}\mbox2usbw.exe') + '</Command><Arguments>' + Arguments +
    '</Arguments></Exec></Actions></Task>', False) and (Schtasks('/Create /F /TN "' + Name + '" /XML "' + FileName + '"') = 0);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  I: Integer;
  Exe, Problem: String;
begin
  if CurStep <> ssPostInstall then exit;
  Installed := True;
  DelTree(ExpandConstant('{app}\*.old'), False, True, False);  { not earlier: DeinitializeSetup may need them }
  RememberSharing;
  Exe := ExpandConstant('{app}\mbox2usbw.exe');
  WizardForm.StatusLabel.Caption := 'Connecting the Mbox 2...';
  Problem := '';
  if not CreateTask(RepairName, 'Starts the Mbox 2''s USB driver again if it failed while Windows was starting.', 'BootTrigger',
      '<UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel>', '--repair', '<ExecutionTimeLimit>PT5M</ExecutionTimeLimit>') or
     not CreateTask(SocketName, 'Gives the Mbox 2 its USB driver when it is plugged into another USB socket.', '',
      '<UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel>', '--set-up-socket', '<ExecutionTimeLimit>PT2M</ExecutionTimeLimit>') or
     { S-1-5-32-545: whoever signs in. }
     not CreateTask(TaskName, 'Shows the Mbox 2 to Windows as a standard USB sound and MIDI device.', 'LogonTrigger',
      '<GroupId>S-1-5-32-545</GroupId><RunLevel>LeastPrivilege</RunLevel>', '--auto',
      '<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>') then
    Problem := 'Windows did not accept the tasks that start the program.'
  else if (Run(Exe, '--set-up-socket') <> 0) or (Run(Exe, '--repair') <> 0) then begin
    Problem := 'Its USB driver did not start. Unplug the Mbox 2, wait 10 seconds and plug it in again.';
    Schtasks('/Run /TN "' + TaskName + '"');
  end
  else if Schtasks('/Run /TN "' + TaskName + '"') <> 0 then
    Problem := 'The program did not start. Restart Windows.'
  else if NoMbox and (Run(Exe, '--driver-status') <> 0) then
    SuppressibleMsgBox('Installed. When you plug in the Mbox 2, it will be recognized automatically.', mbInformation, MB_OK, IDOK)
  else begin
    Problem := 'Windows doesn''t show the Mbox 2 yet. The reason is in the log: %LOCALAPPDATA%\Mbox2Usb\driver.log';
    for I := 1 to 40 do begin
      Sleep(1000);
      if Run(Exe, '--virtual-present') = 0 then begin
        Problem := '';
        break;
      end;
    end;
  end;
  if Problem <> '' then SuppressibleMsgBox('The files are installed, but the Mbox 2 doesn''t work yet.'#13#10#13#10 + Problem, mbError, MB_OK, IDOK);
end;

{ Cancelled or failed: an update leaves the version before it working. }
procedure DeinitializeSetup;
var
  Dll: String;
  Kinds: TArrayOfString;
  I: Integer;
begin
  if Installed or not Updating or not Stopped then exit;
  Kinds := ['', '_x86', '_x64', '_arm64'];
  for I := 0 to GetArrayLength(Kinds) - 1 do begin
    Dll := ExpandConstant('{app}\mbox2fullasio') + Kinds[I];
    if (OldDlls <> '') and FileExists(Dll + OldDlls) then begin
      DeleteFile(Dll + '.dll');  { may be the new one }
      RenameFile(Dll + OldDlls, Dll + '.dll');
    end;
  end;
  Schtasks('/Run /TN "' + TaskName + '"');
end;

{ Asks only about a helper that this installed. The answer to doubt is that it is in use. }
procedure OfferToRemove(const Id, Name, FileName: String; InUse: Boolean);
var
  Installed: Cardinal;
  Code: Integer;
begin
  if not FileExists(FileName) or not RegQueryDWordValue(HKLM, SettingsKey, Id, Installed) or InUse then begin
    Log(Name + ' stays');
    exit;
  end;
  if SuppressibleMsgBox(Name + ' was installed for the Mbox 2, and nothing else seems to use it. Remove it too?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
    Exec(ExpandConstant('{cmd}'), '/c winget uninstall --exact --id ' + Id, '', SW_SHOW, ewWaitUntilTerminated, Code);
end;

{ A music program may still have the driver loaded. Under its own name it could only go at the next restart, and until then
  Setup would refuse to install this again. }
procedure MoveLoadedDriversAway;
var
  Dll, Old: String;
  Kinds: TArrayOfString;
  I: Integer;
begin
  Kinds := ['', '_x86', '_x64', '_arm64'];
  for I := 0 to GetArrayLength(Kinds) - 1 do begin
    Dll := ExpandConstant('{app}\mbox2fullasio') + Kinds[I];
    Old := Dll + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
    if FileExists(Dll + '.dll') and not DeleteFile(Dll + '.dll') and RenameFile(Dll + '.dll', Old) then RestartReplace(Old, '');
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Text, Params: String;
  Before: Cardinal;
  Shared: TArrayOfString;
  UsbipInUse, UsbipdInUse: Boolean;
begin
  if CurUninstallStep = usUninstall then begin
    Run(ExpandConstant('{app}\mbox2usbw.exe'), '--stop');
    Schtasks('/Delete /F /TN "' + TaskName + '"');
    Schtasks('/Delete /F /TN "' + RepairName + '"');
    Schtasks('/Delete /F /TN "' + SocketName + '"');
    MoveLoadedDriversAway;
    { Nothing to give back if it was never plugged in here. Naming the hardware covers every socket it was used in. }
    if FileExists(Usbipd) and Output(Usbipd, 'state', Text) and (Pos('VID_0DBA&PID_3000', Uppercase(Text)) > 0) then begin
      if Run(Usbipd, 'unbind --hardware-id 0dba:3000') <> 0 then
        SuppressibleMsgBox('The Mbox 2 was not given back to its normal driver. With it plugged in, run this as administrator:'#13#10#13#10'usbipd unbind --hardware-id 0dba:3000', mbError, MB_OK, IDOK)
      else if RegQueryDWordValue(HKLM, SettingsKey, SharedBefore, Before) and (Before > 0) then begin
        Params := 'bind --hardware-id 0dba:3000';
        if Before = 2 then Params := Params + ' --force';
        Run(Usbipd, Params);
      end;
    end;
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Mbox2Usb');
  end else if CurUninstallStep = usPostUninstall then begin
    UsbipInUse := not Output(Usbip, 'port', Text) or (Pos('Port ', Text) > 0);
    { usbipd keeps a key here for every device it shares. }
    UsbipdInUse := not RegGetSubkeyNames(HKLM, 'SOFTWARE\usbipd-win\Devices', Shared) or (GetArrayLength(Shared) > 0);
    OfferToRemove(UsbipId, 'usbip-win2', Usbip, UsbipInUse);
    OfferToRemove(UsbipdId, 'usbipd-win', Usbipd, UsbipdInUse);
    RegDeleteKeyIncludingSubkeys(HKLM, SettingsKey);
  end;
end;
