#define MyAppName "RFL AudioLink"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "RadianForgeLabs / RFL Studios"
#define MyAppExeName "RFL.AudioLink.App.exe"
#define SourceDir "..\artifacts\staging"

[Setup]
AppId={{8F9E5A12-3B64-4B7A-9C10-RFLAUDIOLINK}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\RadianForgeLabs\RFL AudioLink
DefaultGroupName=RadianForgeLabs\RFL AudioLink
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\artifacts
OutputBaseFilename=RFL-AudioLink-Setup-{#MyAppVersion}-x64
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
LicenseFile=..\LICENSE
SetupIconFile=..\src\managed\RFL.AudioLink.App\Assets\rfl-audiolink.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\RFL AudioLink Diagnostic CLI"; Filename: "{app}\rfl_audiolink_cli.exe"; Parameters: "list"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "Launch {#MyAppName}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}"
