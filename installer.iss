[Setup]
AppId={{7F3B6C1E-52A4-4E0B-9D2A-4C8E1F6A9B31}
AppName=Fwoomp
AppVersion=1.0.0
DefaultDirName={autopf}\Fwoomp
DefaultGroupName=Fwoomp
DisableProgramGroupPage=yes
OutputDir=output
OutputBaseFilename=Fwoomp-Setup
SetupIconFile=app.ico
UninstallDisplayIcon={app}\Fwoomp.exe
WizardStyle=modern
WizardImageFile=wizard.bmp
WizardSmallImageFile=wizard_small.bmp
Compression=lzma2
SolidCompression=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"
Name: "firewall"; Description: "Allow Fwoomp through Windows Firewall on your home network (needed so your phone can connect)"; GroupDescription: "Network:"

[Files]
Source: "build\Release\Fwoomp.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Fwoomp"; Filename: "{app}\Fwoomp.exe"
Name: "{autodesktop}\Fwoomp"; Filename: "{app}\Fwoomp.exe"; Tasks: desktopicon

[Run]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Fwoomp"" dir=in action=allow program=""{app}\Fwoomp.exe"" enable=yes profile=any remoteip=localsubnet"; Flags: runhidden; Tasks: firewall
Filename: "{app}\Fwoomp.exe"; Description: "Launch Fwoomp"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""Fwoomp"" program=""{app}\Fwoomp.exe"""; Flags: runhidden; RunOnceId: "RemoveFirewallRule"
