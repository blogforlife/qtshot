; QtShot Inno Setup script - DRAFT, not compiled or validated in a clean VM yet.
; Requires Inno Setup 6.3+ (x64compatible). ASCII-only on purpose; see README.md.
;
; Usage:
;   iscc /DStageDir=dist\QtShot /DMyAppVersion=0.1.0 packaging\windows\QtShot.iss
;
; Before the first public release:
;   - Replace the placeholder AppId GUID and keep it unchanged forever after
;     (upgrades require the same AppId).
;   - Review publisher name, icon, privileges and signing configuration.

#ifndef StageDir
  #define StageDir "..\..\dist\QtShot"
#endif
#ifndef MyAppVersion
  #define MyAppVersion "0.1.0"
#endif

[Setup]
; PLACEHOLDER GUID - replace once before first release, then never change it.
AppId={{8D6E4D2A-6B9F-4E2B-9C3A-3F5D7E1B2C4A}
AppName=QtShot
AppVersion={#MyAppVersion}
AppVerName=QtShot {#MyAppVersion}
AppPublisher=QtShot
DefaultDirName={localappdata}\Programs\QtShot
DefaultGroupName=QtShot
DisableProgramGroupPage=yes
; Per-user install by default (no UAC). Switch to admin / Program Files if desired.
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\..\dist\installer
OutputBaseFilename=QtShot-{#MyAppVersion}-x64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\QtShot.exe
; Close a running QtShot before replacing files; the user restarts it manually.
CloseApplications=yes
RestartApplications=no
; SetupIconFile=QtShot.ico
; SignTool=... (configure in the release environment; never commit certificates)

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; Everything produced by deploy.cmd (Qt DLLs, platforms, styles, imageformats,
; sqldrivers\qsqlite.dll, runtime DLLs, licenses). No user data is installed.
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\QtShot"; Filename: "{app}\QtShot.exe"
Name: "{group}\Uninstall QtShot"; Filename: "{uninstallexe}"
Name: "{autodesktop}\QtShot"; Filename: "{app}\QtShot.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\QtShot.exe"; Description: "{cm:LaunchProgram,QtShot}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; Intentionally empty: user data under {localappdata}\QtShot is only removed
; after an explicit confirmation in CurUninstallStepChanged below.

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  DataDir: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    ; Remove only this application's auto-start entry (name "QtShot").
    RegDeleteValue(HKEY_CURRENT_USER,
      'Software\Microsoft\Windows\CurrentVersion\Run', 'QtShot');
  end;

  if CurUninstallStep = usPostUninstall then
  begin
    ; Default button is No: keep settings, pins and logs unless explicitly asked.
    if MsgBox('Also delete QtShot settings, pins and logs?' + #13#10 +
              ExpandConstant('{localappdata}') + '\QtShot' + #13#10 + #13#10 +
              'Choose No to keep your data.' + #13#10 +
              'Custom QTSHOT_CONFIG_DIR / QTSHOT_DATA_DIR directories are never deleted.',
              mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DataDir := ExpandConstant('{localappdata}') + '\QtShot';
      DelTree(DataDir, True, True, True);
    end;
  end;
end;
