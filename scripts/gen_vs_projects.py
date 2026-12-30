#!/usr/bin/env python3
"""Writes the projects in vs/ and both solutions from the file lists in the CMake files.

usage: gen_vs_projects.py [--check]     --check only tells whether they are up to date
"""
import pathlib
import re
import sys
import uuid

root = pathlib.Path(__file__).resolve().parent.parent
NAME = "XvMediaEditor"
STUDIOS = {"2022": ("17", "17.14.37012.4"), "2026": ("18", "18.12.12405.243")}


def guid(name):
    return "{" + str(uuid.uuid5(uuid.NAMESPACE_URL, f"xv/{NAME}/{name}")).upper() + "}"


def cmake_files(directory, target):
    text = re.sub(r"#.*", "", (root / directory / "CMakeLists.txt").read_text(encoding="utf-8"))
    files = []
    for body in re.findall(rf"(?:add_library|add_executable|target_sources)\({target}\s([^)]*)\)", text):
        for name in re.findall(r'[^\s"]+\.(?:cpp|h|rc|qrc)\b', body):
            path = root / name.replace("${PROJECT_SOURCE_DIR}/", "") if "${" in name else root / directory / name
            files.append(path.relative_to(root).as_posix())
    return files


# name, directory, configuration type, properties, extra settings for the compiler and the linker, references, solution folder
PROJECTS = [
    dict(name=NAME, dir="app", type="Application", props=dict(XvUseQt="true", XvDeployQt="true"),
         compile=['<PreprocessorDefinitions>XV_VERSION="$(XvVersion)";%(PreprocessorDefinitions)</PreprocessorDefinitions>'],
         link=["<SubSystem>Windows</SubSystem>",
               "<AdditionalDependencies>Qt6EntryPoint$(XvQtDebug).lib;%(AdditionalDependencies)</AdditionalDependencies>"],
         refs=["XvMedia", "XvMediaEditorUi"], extra=["app/resources/xvmediaeditor.manifest"], manifest=False),
    dict(name="XvMediaEditorUi", dir="app", type="StaticLibrary", props=dict(XvUseQt="true"), refs=["XvMedia"]),
    dict(name="XvMedia", dir="media", type="DynamicLibrary", props=dict(XvUseFFmpeg="true", XvUseVlc="true"),
         compile=["<AdditionalIncludeDirectories>$(XvRoot)media\\src;$(XvVlcDir)sdk\\include;%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>",
                  "<PreprocessorDefinitions>XV_MEDIA_BUILD;XV_HAVE_LIBVLC;%(PreprocessorDefinitions)</PreprocessorDefinitions>"],
         link=["<AdditionalLibraryDirectories>$(XvVlcDir)sdk\\lib;%(AdditionalLibraryDirectories)</AdditionalLibraryDirectories>",
               "<AdditionalDependencies>libvlc.lib;%(AdditionalDependencies)</AdditionalDependencies>"], refs=[]),
    dict(name="test_media", dir="tests", type="Application", props=dict(XvUseFFmpeg="true"), link=["<SubSystem>Console</SubSystem>"],
         refs=["XvMedia"], extra=["app/resources/xvmediaeditor.manifest"], folder="Tests"),
    dict(name="test_app", dir="tests", type="Application", props=dict(XvUseQt="true", XvDeployQt="true"),
         link=["<SubSystem>Console</SubSystem>", "<AdditionalDependencies>Qt6Test$(XvQtDebug).lib;Qt6Network$(XvQtDebug).lib;%(AdditionalDependencies)</AdditionalDependencies>"],
         refs=["XvMedia", "XvMediaEditorUi"], folder="Tests"),
]


def project(p):
    files = cmake_files(p["dir"], p["name"]) + p.get("extra", [])
    kinds = {".cpp": "ClCompile", ".h": "ClInclude", ".rc": "ResourceCompile", ".qrc": "None", ".manifest": "None"}
    if p["name"].startswith("test_"):
        kinds[".manifest"] = "Manifest"
    lines = ['<?xml version="1.0" encoding="utf-8"?>', "<!-- Made by scripts/gen_vs_projects.py from the CMake files -->",
             '<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">', '  <ItemGroup Label="ProjectConfigurations">']
    for c in ("Debug", "Release"):
        lines += [f'    <ProjectConfiguration Include="{c}|x64">', f"      <Configuration>{c}</Configuration>", "      <Platform>x64</Platform>", "    </ProjectConfiguration>"]
    lines += ["  </ItemGroup>", '  <PropertyGroup Label="Globals">', "    <VCProjectVersion>17.0</VCProjectVersion>", "    <Keyword>Win32Proj</Keyword>",
              f"    <ProjectGuid>{guid(p['name'])}</ProjectGuid>", f"    <RootNamespace>{p['name']}</RootNamespace>",
              "    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>"]
    lines += [f"    <{k}>{v}</{k}>" for k, v in p["props"].items()]
    lines += ["  </PropertyGroup>", '  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.Default.props" />',
              "  <!-- The toolset of the Visual Studio that opens the project: v143 in 2022, v145 in 2026 -->",
              '  <PropertyGroup Label="Configuration">', f"    <ConfigurationType>{p['type']}</ConfigurationType>",
              "    <PlatformToolset>$(DefaultPlatformToolset)</PlatformToolset>", "    <CharacterSet>Unicode</CharacterSet>",
              "    <UseDebugLibraries Condition=\"'$(Configuration)'=='Debug'\">true</UseDebugLibraries>",
              "    <UseDebugLibraries Condition=\"'$(Configuration)'=='Release'\">false</UseDebugLibraries>", "  </PropertyGroup>",
              '  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.props" />', '  <ImportGroup Label="PropertySheets">',
              "    <Import Project=\"$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props\" Condition=\"exists('$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props')\" Label=\"LocalAppDataPlatform\" />",
              f'    <Import Project="{NAME}.props" />', "  </ImportGroup>"]
    if p.get("manifest", True) is False:
        lines += ["  <PropertyGroup>", "    <GenerateManifest>false</GenerateManifest>", "  </PropertyGroup>"]
    if p.get("compile") or p.get("link"):
        lines.append("  <ItemDefinitionGroup>")
        for tag, key in (("ClCompile", "compile"), ("Link", "link")):
            if p.get(key):
                lines += [f"    <{tag}>"] + ["      " + x for x in p[key]] + [f"    </{tag}>"]
        lines.append("  </ItemDefinitionGroup>")
    for kind in ("ClInclude", "ClCompile", "ResourceCompile", "None", "Manifest"):
        chosen = sorted((f for f in files if kinds[pathlib.PurePosixPath(f).suffix] == kind), key=str.lower)
        if chosen:
            lines += ["  <ItemGroup>"] + [f'    <{kind} Include="..\\{f.replace("/", chr(92))}" />' for f in chosen] + ["  </ItemGroup>"]
    if p["refs"]:
        lines.append("  <ItemGroup>")
        for r in p["refs"]:
            lines += [f'    <ProjectReference Include="{r}.vcxproj">', f"      <Project>{guid(r)}</Project>", "    </ProjectReference>"]
        lines.append("  </ItemGroup>")
    lines += ['  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.targets" />', f'  <Import Project="{NAME}.targets" />', "</Project>", ""]
    return "\r\n".join(lines)


def solution(studio):
    major, version = STUDIOS[studio]
    cpp, folder = "{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}", "{2150E333-8FDC-42A3-9474-1A3956D46DE8}"
    lines = ["", "Microsoft Visual Studio Solution File, Format Version 12.00", f"# Visual Studio Version {major}",
             f"VisualStudioVersion = {version}", "MinimumVisualStudioVersion = 17.0.31903.59"]
    for p in PROJECTS:
        lines += [f'Project("{cpp}") = "{p["name"]}", "vs\\{p["name"]}.vcxproj", "{guid(p["name"])}"', "EndProject"]
    folders = sorted({p["folder"] for p in PROJECTS if "folder" in p})
    for f in folders:
        lines += [f'Project("{folder}") = "{f}", "{f}", "{guid("folder " + f)}"', "EndProject"]
    lines += [f'Project("{folder}") = "Settings", "Settings", "{guid("folder Settings")}"', "\tProjectSection(SolutionItems) = preProject"]
    lines += [f"\t\t{f} = {f}" for f in ("README.md", f"vs\\{NAME}.props", f"vs\\{NAME}.targets")]
    lines += ["\tEndProjectSection", "EndProject", "Global", "\tGlobalSection(SolutionConfigurationPlatforms) = preSolution",
              "\t\tDebug|x64 = Debug|x64", "\t\tRelease|x64 = Release|x64", "\tEndGlobalSection", "\tGlobalSection(ProjectConfigurationPlatforms) = postSolution"]
    for p in PROJECTS:
        for c in ("Debug", "Release"):
            lines += [f"\t\t{guid(p['name'])}.{c}|x64.{x} = {c}|x64" for x in ("ActiveCfg", "Build.0")]
    lines += ["\tEndGlobalSection", "\tGlobalSection(SolutionProperties) = preSolution", "\t\tHideSolutionNode = FALSE", "\tEndGlobalSection",
              "\tGlobalSection(NestedProjects) = preSolution"]
    lines += [f"\t\t{guid(p['name'])} = {guid('folder ' + p['folder'])}" for p in PROJECTS if "folder" in p]
    lines += ["\tEndGlobalSection", "\tGlobalSection(ExtensibilityGlobals) = postSolution", f"\t\tSolutionGuid = {guid('solution')}", "\tEndGlobalSection", "EndGlobal", ""]
    return "\r\n".join(lines)


outputs = {f"vs/{p['name']}.vcxproj": project(p) for p in PROJECTS}
outputs.update({f"{NAME}_vs{s}.sln": solution(s) for s in STUDIOS})
problems = []
for name, text in outputs.items():
    data = b"\xef\xbb\xbf" + text.encode("utf-8")
    path = root / name
    if "--check" in sys.argv:
        old = path.read_bytes() if path.exists() else b""
        if old.replace(b"\r\n", b"\n") != data.replace(b"\r\n", b"\n"):
            problems.append(f"{name} is out of date")
    else:
        path.write_bytes(data)

versions = {}
for file, pattern in (("CMakeLists.txt", rf"project\({NAME} VERSION ([\d.]+)"), (f"vs/{NAME}.props", r"<XvVersion>([\d.]+)<"),
                      ("app/resources/xvmediaeditor.rc", r'"ProductVersion", "([\d.]+)"')):
    versions[file] = re.search(pattern, (root / file).read_text(encoding="utf-8-sig"))[1]
if len(set(versions.values())) != 1:
    problems.append(f"different versions: {versions}")
print("\n".join(problems + ["Run scripts/gen_vs_projects.py"]) if problems else "vs/ and CMake agree")
sys.exit(bool(problems))
