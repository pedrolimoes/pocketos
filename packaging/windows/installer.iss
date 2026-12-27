; Installs for the current user only and needs no administrator.
; Built by scripts/build_windows_app.py, which passes AppVersion, Source and Output.
#define Name "PocketOS Companion"

[Setup]
AppId={{6D3F0C52-8B7E-4E0B-9C1B-2F5E7A41C9D4}
AppName={#Name}
AppVersion={#AppVersion}
AppPublisher=PocketOS
PrivilegesRequired=lowest
DefaultDirName={autopf}\{#Name}
DisableProgramGroupPage=yes
DisableDirPage=auto
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#Output}
OutputBaseFilename=PocketOS-Companion-Setup-{#AppVersion}
SetupIconFile={#Icon}
UninstallDisplayIcon={app}\{#Name}.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no

[Tasks]
; Only offered once: an update must not undo what was chosen in the app since.
Name: "autostart"; Description: "Start {#Name} when I sign in to Windows"; Flags: unchecked; Check: FirstInstall
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[InstallDelete]
; An older version may contain files that this one does not have.
Type: filesandordirs; Name: "{app}\_internal"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#Name}"; Filename: "{app}\{#Name}.exe"
Name: "{autodesktop}\{#Name}"; Filename: "{app}\{#Name}.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\pocketos-companion.exe"; Parameters: "autostart on"; Flags: runhidden; Tasks: autostart
Filename: "{app}\{#Name}.exe"; Description: "Open {#Name}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{app}\pocketos-companion.exe"; Parameters: "autostart off"; Flags: runhidden; RunOnceId: "Autostart"
Filename: "{app}\pocketos-companion.exe"; Parameters: "quit"; Flags: runhidden; RunOnceId: "Quit"

[Code]
var
  First: Boolean;

function InitializeSetup(): Boolean;
begin
  First := not RegKeyExists(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6D3F0C52-8B7E-4E0B-9C1B-2F5E7A41C9D4}_is1');
  Result := True;
end;

function FirstInstall(): Boolean;
begin
  Result := First;
end;

// Files in use cannot be replaced, so a running companion is asked to close first.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Old: String;
begin
  Result := '';
  Old := ExpandConstant('{app}\pocketos-companion.exe');
  if FileExists(Old) then
    if not Exec(Old, 'quit', '', SW_HIDE, ewWaitUntilTerminated, Code) or (Code <> 0) then
      Result := 'PocketOS Companion is still running. Close it from its icon next to the clock, then try again.';
end;
