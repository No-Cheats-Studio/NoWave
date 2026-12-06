; Windows installer of NoWave (Inno Setup 6; built by .github/workflows/release.yml, job build-windows).
; Installs the standalone application and nowave-cli into {app}, the VST3 plugin into the common VST3
; folder, NoWave's licence, THIRD_PARTY.txt and every licence text of packaging/licenses/.
; The licence texts are named one by one (no wildcard: a missing source then stops ISCC, phase-1
; P08-3); packaging/check_packaging.cmake checks this list against packaging/licenses/.

#define AppName "NoWave"
#define AppPublisher "No Cheats"
#define AppVersion GetEnv("NOWAVE_RELEASE_TAG")
#define BuildDir AddBackslash(SourcePath) + "..\..\build\release\NoWave_artefacts\Release"
#define CliDir AddBackslash(SourcePath) + "..\..\build\release\NoWaveCli_artefacts\Release"
#define SourceRoot AddBackslash(SourcePath) + "..\.."
#define PackagingDir AddBackslash(SourcePath) + ".."
#define BundledLicenseDir AddBackslash(SourcePath) + "..\licenses"

#if AppVersion == ""
  #error NOWAVE_RELEASE_TAG environment variable must be set
#endif

[Setup]
AppId={{7D7228B1-05C9-4C96-BC44-CCF1A45B300A}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\NoWave
DefaultGroupName=NoWave
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\NoWave.exe
PrivilegesRequired=admin
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
OutputBaseFilename=NoWave-{#AppVersion}-Windows-Installer
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"

[Files]
Source: "{#BuildDir}\Standalone\NoWave.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#CliDir}\nowave-cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\VST3\NoWave.vst3\*"; DestDir: "{commoncf}\VST3\NoWave.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceRoot}\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "{#PackagingDir}\THIRD_PARTY.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\AudioUnitSDK-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\CC0-1.0.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\GLEW-Mesa-Khronos-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\HarfBuzz-COPYING.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\JUCE-LICENSE.md"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\JetBrainsMono-OFL.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\MoltenVK-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\MoltenVK-SPIRV-Cross-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\MoltenVK-SPIRV-Headers-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\MoltenVK-SPIRV-Tools-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\MoltenVK-cereal-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\PFFFT-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\SheenBidi-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\SpaceGrotesk-OFL.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\VST3_SDK-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\Vulkan-Headers-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\glm-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\jpeglib-README.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\libpng-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\nlohmann_json-Apache-2.0.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\nlohmann_json-LICENSE.MIT"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\pyroomacoustics-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\tinyobjloader-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\ufbx-LICENSE.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\volk-LICENSE.md"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion
Source: "{#BundledLicenseDir}\zlib-README.txt"; DestDir: "{app}\THIRD_PARTY_LICENSES"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\NoWave"; Filename: "{app}\NoWave.exe"
Name: "{autodesktop}\NoWave"; Filename: "{app}\NoWave.exe"; Tasks: desktopicon
