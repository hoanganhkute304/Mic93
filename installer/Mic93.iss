#ifndef Mic93Version
  #define Mic93Version "3.1.0"
#endif

[Setup]
AppId=Mic93OpenSource
AppName=Mic93
AppVersion={#Mic93Version}
AppPublisher=Mic93
DefaultDirName={localappdata}\Programs\Mic93 Open Source
DefaultGroupName=Mic93 Open Source
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=Mic93_Setup_{#Mic93Version}_open_source
SetupIconFile=..\src\data\logo.ico
UninstallDisplayIcon={app}\Mic93.exe
Compression=lzma2
SolidCompression=yes

[Files]
Source: "..\build\Release\MicEffectsStudio.exe"; DestDir: "{app}"; DestName: "Mic93.exe"; Flags: ignoreversion
Source: "..\src\data\logo.ico"; DestDir: "{app}\src\data"; Flags: ignoreversion
Source: "..\src\data\logo\avatar.png"; DestDir: "{app}\src\data\logo"; Flags: ignoreversion
Source: "..\src\data\fonts\*"; DestDir: "{app}\src\data\fonts"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\src\imgui\LICENSE.txt"; DestDir: "{app}\licenses"; DestName: "Dear-ImGui.txt"; Flags: ignoreversion
Source: "..\src\data\*-LICENSE.txt"; DestDir: "{app}\licenses"; Flags: ignoreversion

[Icons]
Name: "{group}\Mic93"; Filename: "{app}\Mic93.exe"; WorkingDir: "{app}"
