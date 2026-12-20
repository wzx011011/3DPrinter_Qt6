; OWzxSlicer Inno Setup 6 installer script.
; Compiled by .github/workflows/tag-build.yml via:
;   ISCC.exe /DAppVersion=<compiled> /DAppFileVersion=<numeric> /DReleaseDir=<absolute> \
;     /F<output-name> packaging/windows/OWzxSlicer.iss
;
; The installer deploys the complete self-contained build/release payload
; (GUI, CLI, all 6 translation catalogs, Qt runtime, QML plugins, and the
; built-in engine, mixing and reconstruction resources) into {autopf}\OWzxSlicer,
; with optional Start Menu / Desktop shortcuts and file associations.

#ifndef AppVersion
  #error AppVersion must match the compiled application
#endif
#ifndef AppFileVersion
  #error AppFileVersion must be numeric
#endif
#ifndef ReleaseDir
  #error ReleaseDir must point at the verified payload
#endif

#define AppName "OWzxSlicer"
#define AppPublisher "OWzx"
#define AppExeName "OWzxSlicer.exe"
#define AppId "{{6F3C2A1E-7B94-4D21-9E8A-0C5B6D7E8F13}"

[Setup]
AppId={#AppId}
AppName={#AppName}
AppVersion={#AppVersion}
VersionInfoVersion={#AppFileVersion}
VersionInfoProductTextVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL=https://github.com/OWzx/OWzxSlicer
AppSupportURL=https://github.com/OWzx/OWzxSlicer/issues
AppUpdatesURL=https://github.com/OWzx/OWzxSlicer/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
UninstallDisplayIcon={app}\{#AppExeName}
UninstallDisplayName={#AppName} {#AppVersion}
OutputDir=.
OutputBaseFilename=OWzxSlicer-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Per-user install by default; "dialog" lets the user choose per-user vs
; admin (all-users) at runtime without two separate installers.
PrivilegesRequiredOverridesAllowed=dialog
PrivilegesRequired=lowest
DisableProgramGroupPage=yes
MinVersion=10.0

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associatefiles"; Description: "Associate 3D model and G-code files with OWzxSlicer"; GroupDescription: "File associations:"; Flags: unchecked

[Files]
; Deploy the entire self-contained build/release payload recursively.
Source: "{#ReleaseDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

; Register file associations only when the optional task is checked.
[Registry]
Root: HKA; Subkey: "Software\Classes\.3mf\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.3mf"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\.stl\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.stl"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\.obj\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.obj"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\.step\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.step"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\.stp\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.stp"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\.gcode\OpenWithProgids"; ValueType: string; ValueName: "OWzxSlicer.gcode"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatefiles

Root: HKA; Subkey: "Software\Classes\OWzxSlicer.3mf"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer 3MF Model"; Flags: uninsdeletekey; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.stl"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer STL Model"; Flags: uninsdeletekey; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.obj"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer OBJ Model"; Flags: uninsdeletekey; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.step"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer STEP Model"; Flags: uninsdeletekey; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.stp"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer STP Model"; Flags: uninsdeletekey; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.gcode"; ValueType: string; ValueName: ""; ValueData: "OWzxSlicer G-code"; Flags: uninsdeletekey; Tasks: associatefiles

Root: HKA; Subkey: "Software\Classes\OWzxSlicer.3mf\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.stl\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.obj\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.step\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.stp\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles
Root: HKA; Subkey: "Software\Classes\OWzxSlicer.gcode\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: associatefiles

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

; Inno tracks installed files. Never recursively delete a user-selected directory.
