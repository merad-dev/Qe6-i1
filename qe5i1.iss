; مثبّت Qe5 I1 (Inno Setup 6)
; يُبنى من GitHub Actions: iscc /DAppVersion=0.9.0 /DSourceDir=...\dist\Qe5I1 /O...\out installer\qe5i1.iss
#ifndef AppVersion
  #define AppVersion "0.9.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\Qe5I1"
#endif

[Setup]
AppId={{99D74786-1AE3-515F-BC5C-0861D506A787}
AppName=Qe5 I1
AppVersion={#AppVersion}
AppPublisher=ZeroCode
AppPublisherURL=https://t.me/ZeroCode_DR
DefaultDirName={autopf}\Qe5 I1
DefaultGroupName=Qe5 I1
DisableProgramGroupPage=yes
OutputBaseFilename=Qe5I1-Setup-{#AppVersion}
SetupIconFile=..\src\app.ico
UninstallDisplayIcon={app}\Qe5I1.exe
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
AppMutex=Qe5I1_AppMutex
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Qe5 I1"; Filename: "{app}\Qe5I1.exe"
Name: "{group}\{cm:UninstallProgram,Qe5 I1}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Qe5 I1"; Filename: "{app}\Qe5I1.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Qe5I1.exe"; Description: "{cm:LaunchProgram,Qe5 I1}"; Flags: nowait postinstall skipifsilent

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    if MsgBox('Delete Qe5 I1 saved data (chat history, settings and models stored in the models folder)?' + #13#10 +
              'Model files you added from other folders are NOT deleted.',
              mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      DelTree(ExpandConstant('{localappdata}\Qe5I1'), True, True, True);
  end;
end;
