; Inno Setup Script for Signal Forge Audio Labs Classic Vienna 290
; Compatible with Inno Setup 6.x

#define MyAppName "Classic Vienna 290"
#define MyAppVersion "2.0.0"
#define MyAppPublisher "Signal Forge Audio Labs"
#define MyAppURL "https://sfalabs.digital"
#define MyAppExeName "Classic Vienna 290.exe"
#define MyPluginName "Classic Vienna 290.vst3"

[Setup]
AppId={{B290A97C-4F1E-4C2B-9E88-7D5F3A11B290}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\Signal Forge Audio Labs\Classic Vienna 290
DefaultGroupName=Signal Forge Audio Labs\Classic Vienna 290
DisableProgramGroupPage=no
OutputBaseFilename=Classic_Vienna_290_Windows_Setup_v{#MyAppVersion}
OutputDir=..\..\dist\windows
SetupIconFile=..\..\assets\icons\exported\ico\classic_290.ico
Compression=lzma2/ultra64
SolidCompression=yes
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
PrivilegesRequired=admin
Uninstallable=yes
CreateUninstallRegKey=yes
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\classic_290.ico
UninstallFilesDir={app}
ChangesEnvironment=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Types]
Name: "full"; Description: "Full Installation (Recommended)"
Name: "custom"; Description: "Custom Installation"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 64-bit Plugin (Cubase, Ableton, FL Studio, Reaper, Studio One)"; Types: full custom; Flags: checkablealone
Name: "standalone"; Description: "Standalone Application (Run without a DAW)"; Types: full custom; Flags: checkablealone
Name: "docs"; Description: "Documentation & User Guide"; Types: full custom

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Components: standalone; Flags: unchecked

[Files]
; 1. VST3 Plugin (Steinberg 64-bit standard folder)
Source: "..\..\build\ClassicVienna290_artefacts\Release\VST3\{#MyPluginName}\*"; DestDir: "{commoncf}\VST3\{#MyPluginName}"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist; Components: vst3; Check: Is64BitInstallMode
Source: "..\..\build\ClassicVienna290_artefacts\VST3\{#MyPluginName}\*"; DestDir: "{commoncf}\VST3\{#MyPluginName}"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist; Components: vst3; Check: Is64BitInstallMode

; 2. Standalone Application
Source: "..\..\build\ClassicVienna290_artefacts\Release\Standalone\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist; Components: standalone
Source: "..\..\build\ClassicVienna290_artefacts\Standalone\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist; Components: standalone

; 3. Documentation, Icons & Uninstaller Scripts
Source: "..\common\README_INSTALL.txt"; DestDir: "{app}"; DestName: "README.txt"; Flags: ignoreversion; Components: docs
Source: "..\..\assets\icons\exported\ico\classic_290.ico"; DestDir: "{app}"; DestName: "classic_290.ico"; Flags: ignoreversion
Source: "uninstall_windows.bat"; DestDir: "{app}"; DestName: "Uninstall Classic Vienna 290.bat"; Flags: ignoreversion
Source: "uninstall_windows.ps1"; DestDir: "{app}"; DestName: "Uninstall Classic Vienna 290.ps1"; Flags: ignoreversion

[Icons]
; Start Menu Shortcuts
Name: "{group}\{#MyAppName} Standalone"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\classic_290.ico"; Comment: "Concert Grand Piano"; Components: standalone
Name: "{group}\Documentation"; Filename: "{app}\README.txt"; Components: docs
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"; IconFilename: "{app}\classic_290.ico"

; Desktop Shortcut
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\classic_290.ico"; Comment: "Concert Grand Piano"; Tasks: desktopicon; Components: standalone

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent; Components: standalone

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf}\VST3\{#MyPluginName}"
Type: filesandordirs; Name: "{commoncf}\VST3\Bosendorfer Imperial 290.vst3"
Type: filesandordirs; Name: "{userappdata}\Classic Vienna 290"
Type: files; Name: "{userappdata}\Classic Vienna 290.settings"
Type: filesandordirs; Name: "{app}"
Type: dirifempty; Name: "{autopf}\Signal Forge Audio Labs"

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  LicDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    DelTree(ExpandConstant('{commoncf}\VST3\{#MyPluginName}'), True, True, True);
    DelTree(ExpandConstant('{commoncf}\VST3\Bosendorfer Imperial 290.vst3'), True, True, True);
    DelTree(ExpandConstant('{userappdata}\Classic Vienna 290'), True, True, True);
    DeleteFile(ExpandConstant('{userappdata}\Classic Vienna 290.settings'));

    LicDir := ExpandConstant('{userappdata}\SignalForge');
    if FileExists(LicDir + '\ClassicVienna290.lic') or FileExists(LicDir + '\Bosendorfer290.lic') then
    begin
      if not UninstallSilent then
      begin
        if MsgBox('Do you also want to remove your saved Classic Vienna 290 license file?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        begin
          DeleteFile(LicDir + '\ClassicVienna290.lic');
          DeleteFile(LicDir + '\Bosendorfer290.lic');
          RemoveDir(LicDir);
        end;
      end;
    end;

    RemoveDir(ExpandConstant('{autopf}\Signal Forge Audio Labs'));
  end;
end;
