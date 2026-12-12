#define Version GetStringFileInfo("..\build\installed\AniDesk.exe", "ProductVersion")
#ifdef SmokeTest
  #define Product "AniDesk Installer Smoke"
  #define Payload "Fixture.exe"
  #define LegacyRoot "{code:FixtureLegacy}"
#else
  #define Product "AniDesk"
  #define Payload "AniDesk.exe"
  #define LegacyRoot "{localappdata}\AniDesk\data-c"
#endif

[Setup]
AppId=AniDesk.C.{#Product}
AppName={#Product}
AppVersion={#Version}
AppPublisher=AniDesk
VersionInfoVersion={#Version}.0
DefaultDirName={localappdata}\Programs\{#Product}
DisableDirPage=auto
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.14393
#ifdef SmokeTest
AppMutex=Local\AniDesk.C.SetupFixture,Local\AniDesk.C.SetupFixture.Sample
#else
AppMutex=Local\AniDesk.C.Installed,Local\AniDesk.C.Installed.Sample
#endif
CloseApplications=no
SetupMutex=Local\AniDesk.C.Setup
UninstallDisplayIcon={code:ProgramDir}\AniDesk.exe
SetupIconFile=..\src\anidesk.ico
WizardStyle=modern
WizardImageFile=..\src\art\sea.png
WizardSmallImageFile=..\build\pack-tools\logo.png
DisableWelcomePage=no
DisableReadyPage=yes
#ifdef SmokeTest
OutputDir=..\build\pack-tools
OutputBaseFilename=AniDesk-Smoke
#else
OutputDir=..\build
OutputBaseFilename=AniDesk-Setup-x64
#endif
Compression=lzma2/fast
SolidCompression=yes

[Languages]
Name: "zh"; MessagesFile: "..\build\pack-tools\ChineseSimplified.isl"

[Messages]
WelcomeLabel1=欢迎安装 AniDesk
WelcomeLabel2=每周放送、补番进度和已看感想，都收在一处。%n%n本次仅为当前用户安装。你可以在安装时从 C 版便携目录复制记录，原有文件会保留。%n%n内置播放器需要 Microsoft WebView2。缺少时将联网安装此组件。
FinishedHeadingLabel=AniDesk 已就绪
FinishedLabel=打开 AniDesk，从本季番剧中挑一部开始追更吧。
ConfirmUninstall=确定卸载 %1 吗？%n%n追更、补番、观看进度、已看仓库及本地备份都会保留。
SetupAppRunningError=请先从系统托盘退出 %1，或在主窗口按 Ctrl+Q，然后重试。
UninstallAppRunningError=请先从系统托盘退出 %1，或在主窗口按 Ctrl+Q，然后重试。

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"
Name: "startup"; Description: "登录 Windows 时启动 AniDesk"; Flags: unchecked

[Files]
Source: "..\build\installed\{#Payload}"; DestDir: "{code:ProgramDir}"; DestName: "AniDesk.exe"; Flags: ignoreversion
Source: "..\build\WebView2-ThirdPartyNotice.txt"; DestDir: "{code:ProgramDir}"; Flags: ignoreversion
Source: "..\build\browser-extension-c\manifest.json"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\background.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\content.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\core.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\launch.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\popup.css"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\popup.html"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\popup.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\setup.html"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\setup.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\browser-extension-c\widget.js"; DestDir: "{code:ProgramDir}\browser-extension-c"; Flags: ignoreversion
Source: "..\build\pack-tools\MicrosoftEdgeWebview2Setup.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall; Check: NeedsRuntime

[Icons]
Name: "{userprograms}\{#Product}"; Filename: "{code:ProgramDir}\AniDesk.exe"
Name: "{userdesktop}\{#Product}"; Filename: "{code:ProgramDir}\AniDesk.exe"; Tasks: desktopicon
Name: "{userstartup}\{#Product}"; Filename: "{code:ProgramDir}\AniDesk.exe"; Tasks: startup

[InstallDelete]
Type: files; Name: "{userstartup}\{#Product}.lnk"; Tasks: not startup; Check: PreviousInstall
Type: files; Name: "{userdesktop}\{#Product}.lnk"; Tasks: not desktopicon; Check: PreviousInstall

[Run]
Filename: "{code:ProgramDir}\AniDesk.exe"; Description: "启动 AniDesk"; Flags: nowait postinstall skipifsilent

[Code]
const
  WebViewKey = 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
var
  Migration: TWizardPage;
  SourceLabel: TNewStaticText;
  CopyRecords: TNewCheckBox;
  SourceDir: String;
  StoragePage: TWizardPage;
  FollowInstall: TNewCheckBox;
  DataEdit: TNewEdit;
  BrowseData, UseOld: TNewButton;
  DataInfo: TNewStaticText;
  PriorDir, LastRoot: String;
  Legacy: Boolean;

function ProgramDir(Param: String): String;
begin
  Result := WizardDirValue;
  { Preserve the existing executable path when upgrading a flat 0.1.0 install. }
  if not (FileExists(AddBackslash(Result) + 'AniDesk.exe') or
          FileExists(AddBackslash(Result) + 'data-location.txt')) then
    Result := AddBackslash(Result) + 'App';
end;

function DefaultData: String;
begin
  Result := AddBackslash(WizardDirValue) + 'Data';
end;

#ifdef SmokeTest
function FixtureLegacy(Param: String): String;
begin
  Result := AddBackslash(WizardDirValue) + 'legacy-test';
end;
#endif

procedure FollowClick(Sender: TObject);
begin
  DataEdit.Enabled := not FollowInstall.Checked;
  BrowseData.Enabled := DataEdit.Enabled;
  if FollowInstall.Checked then DataEdit.Text := DefaultData;
end;

procedure UseOldClick(Sender: TObject);
begin
  FollowInstall.Checked := False;
  FollowClick(nil);
  DataEdit.Text := PriorDir;
end;

procedure BrowseClick(Sender: TObject);
var
  Dir: String;
begin
  Dir := DataEdit.Text;
  if BrowseForFolder('选择空文件夹或新建文件夹', Dir, True) then DataEdit.Text := Dir;
end;

procedure UpdateStorage;
var
  Text: AnsiString;
  Config, Custom: String;
begin
  if LastRoot = WizardDirValue then exit;
  LastRoot := WizardDirValue;
  PriorDir := '';
  Legacy := False;
  Config := AddBackslash(ProgramDir('')) + 'data-location.txt';
  if FileExists(Config) then begin
    if not LoadStringFromFile(Config, Text) then RaiseException('无法读取原数据位置。');
    PriorDir := UTF8Decode(Text);
    if PriorDir = '' then RaiseException('原数据位置为空，请检查 data-location.txt。');
  end
  else if FileExists(ExpandConstant('{#LegacyRoot}\anidesk.db')) or
          FileExists(ExpandConstant('{#LegacyRoot}\settings.ini')) then begin
    PriorDir := ExpandConstant('{#LegacyRoot}');
    Legacy := True;
  end;
  UseOld.Visible := PriorDir <> '';
  if PriorDir <> '' then
    DataInfo.Caption := '当前数据目录  ' + PriorDir + #13#10#13#10 +
      '更改位置时会复制原数据，保留原目录。若要稍后从设置中迁移，请选择“沿用原目录”。'
  else
    DataInfo.Caption := '追更、补番、续播、感想、封面及本地备份将保存在这里。卸载时保留此目录。';
  Custom := ExpandConstant('{param:DATADIR|}');
  if (Custom = '') and (PriorDir <> '') and (WizardSilent or not Legacy) then Custom := PriorDir;
  if Custom = '' then Custom := DefaultData;
  DataEdit.Text := Custom;
  FollowInstall.Checked := CompareText(Custom, DefaultData) = 0;
  FollowClick(nil);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = StoragePage.ID then UpdateStorage;
end;

function IsDirEmpty(Dir: String): Boolean;
var
  Item: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(Dir) + '*', Item) then begin
    try
      repeat
        if (Item.Name <> '.') and (Item.Name <> '..') then begin
          Result := False;
          break;
        end;
      until not FindNext(Item);
    finally
      FindClose(Item);
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Dir: String;
begin
  Result := '';
  UpdateStorage;
  Dir := RemoveBackslashUnlessRoot(Trim(DataEdit.Text));
  if (Length(Dir) < 4) or (Length(Dir) >= 228) or (Copy(Dir, 2, 2) <> ':\') or
     (Pos('"', Dir) > 0) or (CompareText(Dir, ExpandFileName(Dir)) <> 0) or
     (CompareText(Dir, ProgramDir('')) = 0) or (CompareText(Dir, WizardDirValue) = 0) then
    Result := '请选择独立的本地数据文件夹，例如 E:\AniDesk\Data。'
  else if (PriorDir <> '') and not DirExists(PriorDir) then
    Result := '原数据目录不可用，请检查磁盘后重试。'
  else if (PriorDir = '') and (CompareText(ExtractFileName(Dir), 'data-c') = 0) and
          FileExists(AddBackslash(Dir) + 'anidesk.db') then
    Result := '请选择单独的数据目录。便携版 data-c 可以在下一步作为复制来源。'
  else if (CompareText(PriorDir, Dir) <> 0) and DirExists(Dir) and not IsDirEmpty(Dir) and
          ((PriorDir <> '') or not FileExists(AddBackslash(Dir) + 'anidesk.db')) then
    Result := '目标目录已有文件。请返回选择空文件夹，避免覆盖原有记录。';
  DataEdit.Text := Dir;
end;

function PreviousInstall: Boolean;
begin
  Result := RegKeyExists(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\AniDesk.C.{#Product}_is1');
end;

function HasRuntime(Root: Integer): Boolean;
var
  V: String;
begin
  Result := RegQueryStringValue(Root, WebViewKey, 'pv', V) and (V <> '') and (V <> '0.0.0.0');
end;

function NeedsRuntime: Boolean;
begin
  Result := not (HasRuntime(HKLM32) or HasRuntime(HKCU));
#ifdef SmokeTest
  if Result then RaiseException('WebView2 missing. Smoke test will not install external dependencies.');
#endif
end;

function IsPortable(Dir: String): Boolean;
begin
  Result := (CompareText(ExtractFileName(Dir), 'data-c') = 0) and FileExists(Dir + '\anidesk.db');
end;

procedure PickSource(Sender: TObject);
var
  Dir: String;
begin
  Dir := SourceDir;
  if not BrowseForFolder('选择 C 版的 data-c 文件夹', Dir, False) then exit;
  Dir := RemoveBackslashUnlessRoot(Dir);
  if not IsPortable(Dir) then Dir := AddBackslash(Dir) + 'data-c';
  if not IsPortable(Dir) then begin
    MsgBox('没有找到 data-c\anidesk.db。请选择 C 版便携目录或其中的 data-c 文件夹。', mbError, MB_OK);
    exit;
  end;
  SourceDir := Dir;
  SourceLabel.Caption := SourceDir;
  CopyRecords.Checked := True;
end;

procedure InitializeWizard;
var
  Choose: TNewButton;
  Info: TNewStaticText;
begin
  WizardForm.WelcomeLabel1.Font.Color := $847B00;
  WizardForm.FinishedHeadingLabel.Font.Color := $847B00;
  StoragePage := CreateCustomPage(wpSelectDir, '数据保存位置', '选择保存观看记录与缓存的文件夹');
  FollowInstall := TNewCheckBox.Create(StoragePage);
  FollowInstall.Parent := StoragePage.Surface;
  FollowInstall.SetBounds(0, ScaleY(2), StoragePage.SurfaceWidth, ScaleY(24));
  FollowInstall.Caption := '数据目录跟随安装位置';
  DataEdit := TNewEdit.Create(StoragePage);
  DataEdit.Parent := StoragePage.Surface;
  DataEdit.SetBounds(0, ScaleY(36), StoragePage.SurfaceWidth - ScaleX(90), ScaleY(24));
  BrowseData := TNewButton.Create(StoragePage);
  BrowseData.Parent := StoragePage.Surface;
  BrowseData.SetBounds(StoragePage.SurfaceWidth - ScaleX(80), ScaleY(34), ScaleX(80), ScaleY(26));
  BrowseData.Caption := '浏览…';
  BrowseData.OnClick := @BrowseClick;
  FollowInstall.OnClick := @FollowClick;
  DataInfo := TNewStaticText.Create(StoragePage);
  DataInfo.Parent := StoragePage.Surface;
  DataInfo.WordWrap := True;
  DataInfo.AutoSize := False;
  DataInfo.ShowAccelChar := False;
  DataInfo.SetBounds(0, ScaleY(76), StoragePage.SurfaceWidth, ScaleY(93));
  UseOld := TNewButton.Create(StoragePage);
  UseOld.Parent := StoragePage.Surface;
  UseOld.SetBounds(0, ScaleY(175), ScaleX(115), ScaleY(26));
  UseOld.Caption := '沿用原目录';
  UseOld.OnClick := @UseOldClick;
  Migration := CreateCustomPage(StoragePage.ID, '带上之前的观看进度', '从 C 版便携目录复制到选定的数据目录');
  Info := TNewStaticText.Create(Migration);
  Info.Parent := Migration.Surface;
  Info.AutoSize := False;
  Info.WordWrap := True;
  Info.SetBounds(0, 0, Migration.SurfaceWidth, ScaleY(62));
  Info.Caption := '复制追更、补番、续播位置、已看仓库和外观设置。原文件保留，两版之后各自保存。' + #13#10#13#10 +
                  '首次使用可直接点“下一步”。';
  CopyRecords := TNewCheckBox.Create(Migration);
  CopyRecords.Parent := Migration.Surface;
  CopyRecords.SetBounds(0, ScaleY(74), Migration.SurfaceWidth, ScaleY(22));
  CopyRecords.Caption := '复制便携版数据';
  SourceLabel := TNewStaticText.Create(Migration);
  SourceLabel.Parent := Migration.Surface;
  SourceLabel.AutoSize := False;
  SourceLabel.WordWrap := True;
  SourceLabel.ShowAccelChar := False;
  SourceLabel.SetBounds(ScaleX(16), ScaleY(103), Migration.SurfaceWidth - ScaleX(16), ScaleY(54));
  SourceDir := ExpandConstant('{src}\data-c');
  if (not WizardSilent) and IsPortable(SourceDir) then begin
    SourceLabel.Caption := SourceDir;
    CopyRecords.Checked := not WizardSilent;
  end else begin
    SourceDir := '';
    SourceLabel.Caption := '尚未选择便携目录';
  end;
  Choose := TNewButton.Create(Migration);
  Choose.Parent := Migration.Surface;
  Choose.SetBounds(ScaleX(16), ScaleY(162), ScaleX(130), ScaleY(27));
  Choose.Caption := '选择便携目录…';
  Choose.OnClick := @PickSource;
end;

function AlreadyHasData: Boolean;
begin
  Result := (PriorDir <> '') or FileExists(AddBackslash(DataEdit.Text) + 'anidesk.db');
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = Migration.ID) and AlreadyHasData;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = StoragePage.ID then begin
    DataEdit.Text := RemoveBackslashUnlessRoot(Trim(DataEdit.Text));
    if Length(DataEdit.Text) < 4 then begin
      MsgBox('请先选择一个数据文件夹。', mbError, MB_OK);
      Result := False;
    end;
  end;
  if (CurPageID = Migration.ID) and CopyRecords.Checked and not IsPortable(SourceDir) then begin
    PickSource(nil);
    Result := IsPortable(SourceDir);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  Args: String;
begin
  if CurStep <> ssPostInstall then exit;
  WizardForm.StatusLabel.Caption := '正在准备数据目录并校验记录…';
  Args := '--configure-data "' + DataEdit.Text + '"';
  if Legacy then Args := Args + ' --legacy';
  if (not Exec(ExpandConstant('{code:ProgramDir}\AniDesk.exe'), Args, '', SW_HIDE, ewWaitUntilTerminated, Code)) or
      (Code <> 0) then RaiseException('无法配置数据目录。原数据已保留，请检查目录、空间及写入权限后重试。');
  if (not WizardSilent) and CopyRecords.Checked and (not AlreadyHasData) then begin
    WizardForm.StatusLabel.Caption := '正在复制便携版数据…';
    if (not Exec(ExpandConstant('{code:ProgramDir}\AniDesk.exe'), '--import-portable "' + SourceDir + '"',
                 '', SW_HIDE, ewWaitUntilTerminated, Code)) or (Code <> 0) then
      MsgBox('未能复制便携版数据。原始数据仍在，可以在设置中导入备份。', mbError, MB_OK);
  end;
  if NeedsRuntime then begin
    WizardForm.StatusLabel.Caption := '正在配置内置播放器…';
    Exec(ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe'), '/silent /install', '', SW_HIDE, ewWaitUntilTerminated, Code);
    if NeedsRuntime then
      SuppressibleMsgBox('尚未检测到 WebView2。联网后可在播放器中点击“获取 WebView2”。', mbInformation, MB_OK, IDOK);
  end;
end;
