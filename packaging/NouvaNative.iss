#ifndef AppVersion
  #error Run scripts/publish-native.ps1 -Installer
#endif

[Setup]
AppId={{2054D29F-CA6F-42A2-860B-4BFAFEA5FB52}
AppName=MultiAudio Nouva
AppVerName=MultiAudio Nouva {#AppVersion}
AppVersion={#AppVersion}
AppPublisher=Quorraa
AppPublisherURL=https://github.com/quorraa/MultiAudio-Nouva
AppSupportURL=https://github.com/quorraa/MultiAudio-Nouva/blob/main/docs/first-steps.md
AppUpdatesURL=https://github.com/quorraa/MultiAudio-Nouva/releases/latest
VersionInfoVersion={#AppVersion}.0
DefaultDirName={localappdata}\Programs\MultiAudio Nouva Native
DefaultGroupName=MultiAudio Nouva
AllowNoIcons=yes
DisableWelcomePage=no
DisableProgramGroupPage=yes
DisableDirPage=yes
DisableReadyPage=yes
PrivilegesRequired=lowest
MinVersion=10.0.19041
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\MultiAudioNouva.exe
OutputDir={#OutFolder}
OutputBaseFilename=MultiAudioNouva-{#AppVersion}-win-x64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
WizardSizePercent=110
SetupIconFile={#Art}\nouva.ico
WizardImageFile={#Art}\setup.bmp
WizardSmallImageFile={#Art}\mark.bmp
WizardImageStretch=yes
CloseApplications=yes
RestartApplications=no

[LangOptions]
DialogFontSize=11
WelcomeFontSize=18

[Messages]
WelcomeLabel1=Set up MultiAudio Nouva
WelcomeLabel2=Play one audio source through several speakers.%n%nThis installs Nouva {#AppVersion} for your Windows account. You can choose shortcuts on the next screen.%n%nWhen you first open Nouva, a guide helps you connect your player and test each speaker. You can start without a virtual audio driver.%n%nUpdating? Quit Nouva from the tray first. Your saved mix stays in place.
WizardSelectTasks=Make Nouva easy to find
SelectTasksDesc=Choose how to open Nouva.
SelectTasksLabel2=Both shortcuts are optional. You can always open Nouva from the Start menu.%n%nIf you choose to start at sign-in, Nouva waits in the tray with playback stopped.
FinishedHeadingLabel=Nouva is ready
FinishedLabel=Open Nouva to choose a source and speakers. If you already have a mix, it opens with your settings.%n%nLook for the reel icon beside the clock or under hidden icons. Right-click it and choose Setup guide to start again.
FinishedLabelNoIcons=Open Nouva to choose your source and speakers. Right-click the reel beside the clock to reopen Setup guide.

[Tasks]
Name: "startup"; Description: "Open Nouva in the notification area when I sign in"; Flags: unchecked
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#Binary}"; DestDir: "{app}"; Flags: ignoreversion
Source: "FirstSteps.html"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\MultiAudio Nouva"; Filename: "{app}\MultiAudioNouva.exe"
Name: "{group}\Nouva setup guide"; Filename: "{app}\MultiAudioNouva.exe"; Parameters: "--setup"
Name: "{group}\Nouva first steps"; Filename: "{app}\FirstSteps.html"
Name: "{userdesktop}\MultiAudio Nouva Native"; Filename: "{app}\MultiAudioNouva.exe"; Tasks: desktopicon
Name: "{userstartup}\MultiAudio Nouva Native"; Filename: "{app}\MultiAudioNouva.exe"; Parameters: "--tray"; Tasks: startup

[InstallDelete]
Type: files; Name: "{userprograms}\MultiAudio Nouva Native.lnk"; Check: OwnShortcut('{userprograms}')
Type: files; Name: "{userstartup}\MultiAudio Nouva Native.lnk"; Check: OwnShortcut('{userstartup}'); Tasks: not startup
Type: files; Name: "{userdesktop}\MultiAudio Nouva Native.lnk"; Check: OwnShortcut('{userdesktop}'); Tasks: not desktopicon

[Run]
Filename: "{app}\MultiAudioNouva.exe"; Parameters: "--show"; Description: "Open Nouva"; Flags: nowait postinstall skipifsilent
Filename: "{app}\FirstSteps.html"; Description: "Read the offline first steps guide"; Flags: shellexec nowait postinstall skipifsilent unchecked

[Code]
function OwnShortcut(Folder: String): Boolean;
var
  Link: String;
  Shell, Shortcut: Variant;
begin
  Result := False;
  Link := ExpandConstant(Folder + '\MultiAudio Nouva Native.lnk');
  if not FileExists(Link) then exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Shortcut := Shell.CreateShortcut(Link);
    Result := CompareText(Shortcut.TargetPath, ExpandConstant('{app}\MultiAudioNouva.exe')) = 0;
  except
    Log('Leaving an unrecognized shortcut in place.');
  end;
end;

function GetWorkArea(Action, Param: Cardinal; var Rect: TRect; Flags: Cardinal): Boolean;
  external 'SystemParametersInfoW@user32.dll stdcall';

procedure InitializeWizard;
var
  Area: TRect;
  Ratio, FitHeight: Integer;
begin
  if GetWorkArea(48, 0, Area, 0) then begin
    { Grow the standard DPI-scaled wizard on roomy desktops. }
    Ratio := (Area.Right - Area.Left) * 55 div WizardForm.Width;
    FitHeight := (Area.Bottom - Area.Top) * 72 div WizardForm.Height;
    if Ratio > FitHeight then Ratio := FitHeight;
    if Ratio > 145 then Ratio := 145;
    if Ratio > 100 then begin
      WizardForm.Width := WizardForm.Width * Ratio div 100;
      WizardForm.Height := WizardForm.Height * Ratio div 100;
    end;
  end;
end;

procedure AlignBody(Control: TControl; LeftEdge: Integer);
begin
  Control.Width := Control.Width + Control.Left - LeftEdge;
  Control.Left := LeftEdge;
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Picture: TBitmapImage;
  LeftEdge: Integer;
begin
  if (CurPageID <> wpWelcome) and (CurPageID <> wpFinished) then exit;
  if CurPageID = wpWelcome then Picture := WizardForm.WizardBitmapImage
  else Picture := WizardForm.WizardBitmapImage2;
  { Inno anchors the artwork's height on resize but normally fixes its width. }
  Picture.Width := Picture.Height * 164 div 314;
  LeftEdge := Picture.Width + ScaleX(22);
  if CurPageID = wpWelcome then begin
    AlignBody(WizardForm.WelcomeLabel1, LeftEdge);
    AlignBody(WizardForm.WelcomeLabel2, LeftEdge);
  end else begin
    AlignBody(WizardForm.FinishedHeadingLabel, LeftEdge);
    AlignBody(WizardForm.FinishedLabel, LeftEdge);
    AlignBody(WizardForm.RunList, LeftEdge);
    AlignBody(WizardForm.YesRadio, LeftEdge);
    AlignBody(WizardForm.NoRadio, LeftEdge);
    WizardForm.FinishedLabel.AdjustHeight;
    WizardForm.RunList.Top := WizardForm.FinishedLabel.Top + WizardForm.FinishedLabel.Height + ScaleY(16);
  end;
end;
