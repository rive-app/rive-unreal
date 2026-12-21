import os
import re
import glob
import shutil
import argparse
import subprocess
import sys
import stat
from pathlib import Path
from enum import Enum
import importlib.util
import contextlib

parser = argparse.ArgumentParser(description="""
Build and copy rive C++ runtime library and copy it and it headers into the correct location for unreal

The following steps are performed:
On Windows:
    * Build Rive Windows Binary debug and release
    * Copy binaries to Plugins/Rive/Source/ThirdParty/RiveLibrary/Libraries/Win64
    * Build Android Binary debug and release
    * Copy binaries to Plugins/Rive/Source/ThirdParty/RiveLibrary/Libraries/Android
On Mac:
    * Build Rive Mac Binary debug and release
    * Copy binaries to Plugins/Rive/Source/ThirdParty/RiveLibrary/Libraries/Mac
    * Build iOS Binary debug and release
    * Copy binaries to Plugins/Rive/Source/ThirdParty/RiveLibrary/Libraries/iOS
Finally on all platforms:
    * Copy includes from rive_runtime_path/include to Plugins/Rive/Source/ThirdParty/RiveLibrary/Includes
    * Copy includes from rive_runtime_path/renderer/include to Plugins/Rive/Source/ThirdParty/RiveLibrary/Includes
    * Copy generated exports from build_path/include/generated/shaders from to Plugins/Rive/Source/ThirdParty/RiveLibrary/Includes
    * Copy generated shaders build_path/include/generated/shaders from to Plugins/Rive/Shaders/Private/Rive/Generated
    * Copy unreal static shaders from rive_runtime_path/renderer/src/unreal to Plugins/Rive/Shaders/Private/Rive

The External target is the exception to all of the above. It builds a directory
given on the command line rather than one of the platforms named here, and
stages the libraries it produces into a plugin of that directory's choosing. It
adds none of the default build arguments and copies no includes, so the caller
describes the whole build through the --external_* options.
""")

parser.add_argument("-c", "--clean", action="store_true", default=False, help="Remove generated build output directories before building")
parser.add_argument("-d", "--disable_scripting", action="store_true", default=False, help="disable scripting")
parser.add_argument("--scripting_vm", choices=['luau', 'wasm', 'both'], default='both', help="Which scripts the runtime can run: Luau, AnimaScript (wasm, through WAMR), or both")
parser.add_argument("-p", "--rive_runtime_path", type=str, help="path to rive runtime root folder, if not specified default path is used")
parser.add_argument("-t", "--build_rive_tests", action='store_true',  default=False, help="If set, gms, goldens and player will be built and copied as well")
parser.add_argument("-r", "--raw_shaders", action='store_true', default=False, help="If set, --raw_shaders will be passed to the premake file for building")
parser.add_argument("-n", "--no_build", action='store_true', default=False, help="If set, does not build the runtime, only generate shaders")
parser.add_argument("-R", "--release_only", action='store_true', default=False, help="If set, does not build the debug runtime, only the release")
parser.add_argument("--external_path", type=str, default=None, help="External target only: the directory to build, which must contain a premake5.lua")
parser.add_argument("--external_out", type=str, default="out", help="External target only: build output directory, relative to --external_path")
parser.add_argument("--external_build_args", type=str, default="", help="External target only: arguments handed to build_rive verbatim. External adds none of the defaults the named platforms get, so this must list everything the build needs")
parser.add_argument("--external_lib_ext", type=str, default=".a", help="External target only: file extension of the libraries the build produces")
parser.add_argument("--external_rive_libs", type=str, default=None, help="External target only: directory to copy the runtime libraries into, relative to --external_path")
parser.add_argument("--external_test_libs", type=str, default=None, help="External target only: directory to copy the gms/goldens/player libraries into, relative to --external_path. Omit to skip them")
parser.add_argument("--external_extra_test_libs", type=str, default="", help="External target only: comma separated targets to stage with the test libraries rather than the runtime ones. Names a target, the same way the build does")
parser.add_argument("-s", "--with_rive_test_signature", action='store_true', default=False, help="TESTING ONLY. Swaps the script verification public key for the one matching SampleSigningContext's sample keypair, so .riv files signed locally (RIVE_LOCAL_SIGNING=1 in the editor) will verify. NEVER use for a shipping build -- it accepts .riv files any attacker could produce.")
parser.add_argument("--disable_lto", action='store_true', default=False, help="If set, disable Link Time Optimization (LTO). Increases compatibility with different compiler versions, such as when compiling for FAB submission.")

class PlatformBuildTypes(Enum):
    Windows = 'Windows'
    Android = 'Android'
    Mac = 'Mac'
    iOS = 'iOS'
    Linux = 'Linux'
    External = 'External'

    def __str__(self):
        return self.value

    @staticmethod
    def to_shader_arch(e):
        if PlatformBuildTypes.Windows == e:
            return 'windows'
        elif PlatformBuildTypes.Mac == e:
            return 'mac/x64'
        elif PlatformBuildTypes.Linux == e:
            return 'linux'
        elif PlatformBuildTypes.Android == e:
            return 'android'
        elif PlatformBuildTypes.iOS == e:
            return 'ios'
        else:
            raise ValueError(f"No shader arch for platform: {e}")

    @staticmethod
    def from_string(s):
        try:
            return PlatformBuildTypes[s]
        except KeyError:
            raise ValueError()

parser.add_argument("platforms", nargs='*', type=PlatformBuildTypes, choices=list(PlatformBuildTypes), help="the platforms to build, none will just build all appropriate")

PREFERED_MSVC = "14.38"

args = parser.parse_args()

script_directory = os.path.dirname(os.path.abspath(__file__))
gms_directory = os.path.abspath(os.path.join(script_directory, "../../../GM"))

clean_paths = [
    os.path.join(script_directory, "..", "..", "..", "..", "..", "runtime", "out"),
    os.path.join(script_directory, "..", "..", "Source", "ThirdParty", "RiveLibrary", "Includes"),
    os.path.join(script_directory, "..", "..", "Shaders", "Private", "Rive", "Generated"),
]

targets = [
    'rive',
    'rive_decoders',
    'rive_harfbuzz',
    'rive_pls_renderer',
    'rive_sheenbidi',
    'miniaudio',
    'rive_opus',
    'rive_yoga',
    'libpng',
    'libjpeg',
    'libwebp',
    'zlib'
]

if not args.disable_scripting:
    if args.scripting_vm in ('luau', 'both'):
        targets.append('luau_vm')
    if args.scripting_vm in ('wasm', 'both'):
        targets.append('wamr')

test_targets = [
    'gms',
    "goldens",
    'player',
    'tools_common'
]

@contextlib.contextmanager
def pushd(new_dir):
    previous_dir = os.getcwd()
    os.chdir(new_dir)
    try:
        yield
    finally:
        os.chdir(previous_dir)

class CompileResult(Enum):
    SUCCESS=1 # compile finished succesfully
    FAILED=2 # compile failed because of some error
    NEEDS_CLEAN=3 # compile failed because premake arguments did not match, we should try again with clean
    NOT_STARTED=4 # no compile attempted

class CompilePass(object):
    """ 
    Represents something that needs to be compiled 
    @rive_runtime_path, the absolute path to the dir containing the rive-runtime repo
    @root_dir the dir to compile from, should contain a premake5.lua file
    @out_dir the directory we want the output to go
    @is_release if this is a release build
    @build_type this is how the projects get compiled, like ios, android etc..
    @use_default_args if the arguments every named platform shares should be added
    @kwargs and extra arguments to pass to build_rive.sh
    """
    def __init__(self, rive_runtime_path:str, root_dir:str, out_dir:str, is_release:bool, build_type:str, targets:list, use_default_args:bool=True, **kwargs):
        # for debugging, basically adds a var for each key passed in
        self.__dict__.update(kwargs)
        self.out_dir = out_dir
        self.root_dir = root_dir
        # this does not need to be a member var, it is for ease of debugging
        self.targets = targets
        # used to check if this compile was succesful
        self.success = CompileResult.NOT_STARTED
        # extra args passed in to be passed to build_script
        aux_command_args = ["--"+str(key)  + "=" + str(value) for key, value in kwargs.items()]
        # build script path generation
        build_script = os.path.join(rive_runtime_path, "build", "build_rive")
        if sys.platform.startswith('win32'):
            build_script = f"powershell -File {build_script}.ps1"
        else:
            build_script = f"{build_script}.sh"
        
        if args.no_build:
            build_script = f"{build_script} nobuild "
            
        DEFAULT_ARGS = ["\"--with_rive_audio=external\"",
                        "\"--with_rive_opus\"",
                        "\"--for_unreal\"",
                        "\"--no_gl\"",
                        "\"--cpp20\"",
                        "\"--with_rive_canvas\"",
                        "\"--track_rive_shader_id\""]

        # The caller supplies the whole argument list instead.
        if not use_default_args:
            DEFAULT_ARGS = []

        # default command to use, build_rive.sh includes --with_rive_layout and --with_rive_text automatically
        if build_type != '' and build_type is not None:
            command_args = build_type.split() + DEFAULT_ARGS
        else:
            command_args = DEFAULT_ARGS
        if is_release:
            command_args.append("release")
        if args.raw_shaders:
            command_args.append("\"--raw_shaders\"")
        if args.disable_lto:
            command_args.append("\"--no-lto\"")
        if not args.disable_scripting:
            command_args.append("\"--with_rive_scripting\"")
            command_args.append(f"\"--scripting_vm={args.scripting_vm}\"")
        if args.with_rive_test_signature:
            # Testing only: accept .riv files signed with the sample keypair
            # (editor exports with RIVE_LOCAL_SIGNING=1). See the runtime's premake5.lua.
            command_args.append("\"--with_rive_test_signature\"")

        # Anything not in PlatformBuildTypes pins its own toolset.
        tools_version = self.get_tools_version() if use_default_args else None
        if tools_version is not None:
            command_args.extend([f"--toolsversion={tools_version}"])

        command_args.extend(aux_command_args)

        if self.targets is not None:
            # if we have targets, append them to the command. otherwise it just builds everything
            command_args.append("\"--\"")
            command_args.extend(self.targets)

        self.command = build_script.split(" ") + command_args
        # command used when passing clean to build_rive
        self.clean_command = build_script.split(" ") + ["clean"] + command_args

    def get_tools_version(self) -> str:
        if sys.platform.startswith('win32'):
            # MSVC Tools are in subfolders with names that match the version they are. this will make a list of those folder names
            msvc_root = os.environ['MSVC_ROOT'] if "MSVC_ROOT" in os.environ.keys() else "C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\\VC\\Tools\\MSVC"
            versions = os.listdir(msvc_root)
            prefered_versions = [version for version in versions if PREFERED_MSVC in version]
            #  if we have versions that match our prefered major and minor version sort by revision and return highest
            if len(prefered_versions) > 0:
                sorted_versions = sorted(prefered_versions, key=lambda x:int(x.split('.')[-1]), reverse=True)
                return sorted_versions[0]
            # sort the folders to get the latest version first and return it
            versions.sort()
            return versions[0]
        
        return None

    def try_build(self) -> bool:
        """Attempt to build, if fails, tries to build again with clean. returns true if succesful, false otherwise"""
        # move to our root build dir
        os.chdir(self.root_dir)
        #set RIVE_OUT otherwise the ouput dir won't match
        os.environ["RIVE_OUT"]=self.out_dir
        command = self.command
        # do we have an out dir? if so make sure '.rive_premake_args' exsits. If not delete the out dir
        if os.path.exists(self.out_dir):
            if not os.path.exists(os.path.join(self.out_dir, ".rive_premake_args")):
                shutil.rmtree(self.out_dir)

        # try the command
        self.success = execute_command(command)

        if self.success == CompileResult.NEEDS_CLEAN:
            # try again with clean
            self.success = execute_command(self.clean_command)

        return self.success == CompileResult.SUCCESS

def execute_command(cmd) -> bool:
    """attempt to run cmd in another process, piping output to this process stdout. returns a CompileResult"""
    if sys.platform.startswith('darwin') or sys.platform.startswith('linux'):
        cmd = " ".join(cmd)
    print_green(f'Executing {cmd}')
    process = subprocess.Popen(cmd,
        shell=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        universal_newlines=True
    )

    ret = CompileResult.SUCCESS

    for output in iter(process.stdout.readline, ""):
        if output:
            if 'error: premake5 arguments for current build do not match previous arguments' in output or "If you wish to overwrite the existing build, please use 'clean'" in output:
                ret = CompileResult.NEEDS_CLEAN
            elif ('error:' in output.lower() or 'error :' in output.lower()) and 'Structured output' not in output and '0 Error' not in output:
                print_red(f'{output.strip()}')
                if ret == CompileResult.SUCCESS:
                    # always prefer clean, so only set failed if we have not set clean
                    ret = CompileResult.FAILED
            else:
                print(output.strip())

    process.wait()
    return ret


def execute_premake_bootstrap(rive_runtime_path) -> bool:
    """attempt to run cmd in another process, piping output to this process stdout. returns a CompileResult"""

    ret = CompileResult.SUCCESS
    with pushd(script_directory):
        custom_env = {
            **os.environ,
            "SCRIPT_DIR": Path(rive_runtime_path) / "build",
            "HOST_MACHINE": "linux",
        }    

        cmd = ['bash', 'bootstrap_premake.sh']
    
        if sys.platform.startswith('darwin') or sys.platform.startswith('linux'):
            cmd = " ".join(cmd)
        
        print_green(f'Executing {cmd}')
        process = subprocess.Popen(cmd,
                                   shell=True,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT,
                                   text=True,
                                   bufsize=1,
                                   universal_newlines=True,
                                   env=custom_env
                                   )
        
        for output in iter(process.stdout.readline, ""):
            if output:
                if ('error:' in output.lower() or 'error :' in output.lower()) and 'Structured output' not in output and '0 Error' not in output:
                    print_red(f'{output.strip()}')
                    if ret == CompileResult.SUCCESS:
                        ret = CompileResult.FAILED
                else:
                    print(output.strip())

        process.wait()
        
    return ret == CompileResult.SUCCESS and process.returncode == 0

def print_green(text):
    print(f'\033[32m{text}\033[0m')


def print_red(text):
    print(f'\033[91m{text}\033[0m')

def main(rive_runtime_path):
    print_green(f"using runtime location {rive_runtime_path}")
    
    if args.clean:
        clean_build_artifacts()

    if args.platforms and PlatformBuildTypes.External in args.platforms:
        # External stages into its own plugin and copies no includes.
        # Any other platform named alongside it is ignored.
        if not do_external(rive_runtime_path, True):
            sys.exit(1)
        return

    if sys.platform.startswith('darwin'):
        os.environ["MACOSX_DEPLOYMENT_TARGET"] = '11.0'

        if args.platforms is None or len(args.platforms) < 1:
            args.platforms = [PlatformBuildTypes.Mac, PlatformBuildTypes.iOS]

        if PlatformBuildTypes.Mac in args.platforms:
            if not do_mac(rive_runtime_path, True) or not do_mac(rive_runtime_path, False):
                return
            
        if PlatformBuildTypes.iOS in args.platforms:
            if not do_ios(rive_runtime_path, True) or not do_ios(rive_runtime_path, False):
                return
        
    elif sys.platform.startswith('win32'):
        if args.platforms is None or len(args.platforms) < 1:
            args.platforms = [PlatformBuildTypes.Windows, PlatformBuildTypes.Android]
        # add rive build dir to path if it's not already there
        build_path = os.path.join(rive_runtime_path, "build")
        if build_path not in os.environ["PATH"]:
            os.environ["PATH"] = os.environ["PATH"] + ";" + build_path

        if PlatformBuildTypes.Windows in args.platforms:
            if not do_windows(rive_runtime_path, True) or not do_windows(rive_runtime_path, False):
                return
        
        os.chdir(rive_runtime_path)

        if PlatformBuildTypes.Android in args.platforms:
            if not do_android(rive_runtime_path, True) or not do_android(rive_runtime_path, False):
                return
        
        os.chdir(rive_runtime_path)
    elif sys.platform.startswith('linux'):
        if args.platforms is None or len(args.platforms) < 1:
            args.platforms = [PlatformBuildTypes.Linux, PlatformBuildTypes.Android]

        if PlatformBuildTypes.Linux in args.platforms:
            if not do_linux(rive_runtime_path, True) or not do_linux(rive_runtime_path, False):
                return
            
        if PlatformBuildTypes.Android in args.platforms:
            if not do_android(rive_runtime_path, True) or not do_android(rive_runtime_path, False):
                return

        
    else:
        print_red("Unsupported platform")
        return

    copy_includes(rive_runtime_path)

def get_unreal_linux_toolchain_bin():
    """
    Locate the bundled clang toolchain 'bin' dir of the associated Unreal Engine.
    """
    import json, glob
    engine_dir = os.environ.get("RIVE_UNREAL_ENGINE")
    if not engine_dir:
        uproject = os.path.abspath(os.path.join(
            script_directory, "..", "..", "..", "..", "rive_unreal.uproject"))
        if os.path.exists(uproject):
            try:
                with open(uproject) as f:
                    assoc = json.load(f).get("EngineAssociation", "").strip()
            except (ValueError, OSError):
                assoc = ""
            if assoc.startswith("/") or assoc.startswith("~"):
                engine_dir = os.path.expanduser(assoc)
            elif assoc.startswith("{"):
                # UE writes the GUID with or without braces, so match on
                # neither, case insensitively.
                guid_key = assoc.strip("{}").lower()
                install_ini = os.path.expanduser(
                    "~/.config/Epic/UnrealEngine/Install.ini")
                if os.path.exists(install_ini):
                    in_installations = False
                    with open(install_ini) as f:
                        for line in f:
                            line = line.strip()
                            if line.startswith("["):
                                in_installations = (line.lower() == "[installations]")
                            elif in_installations and "=" in line:
                                key, path = line.split("=", 1)
                                if key.strip().strip("{}").lower() == guid_key:
                                    engine_dir = path.strip()
                                    break
    if not engine_dir or not os.path.isdir(engine_dir):
        return None
    pattern = os.path.join(engine_dir, "Engine", "Extras", "ThirdPartyNotUE", "SDKs",
                           "HostLinux", "Linux_x64", "*",
                           "x86_64-unknown-linux-gnu", "bin")
    matches = sorted(glob.glob(pattern))
    return matches[-1] if matches else None

def do_linux(rive_runtime_path, release):
    if args.release_only and not release:
        return True

    if not execute_premake_bootstrap(rive_runtime_path):
        print_red("Exiting due to errors bootstrapping premake...")
        return False
    
    should_build_tests = args.build_rive_tests and release

    # Build with the engine's clang toolchain so the libs use libc++ (matching Unreal's
    # module ABI). Prepending its bin dir makes premake's `clang`/`clang++` resolve to it.
    toolchain_bin = get_unreal_linux_toolchain_bin()
    if not toolchain_bin:
        print_red("ERROR: could not locate the Unreal engine clang toolchain. The Linux libs "
                  "must be built with it so they use libc++ and the engine sysroot. Set "
                  "$RIVE_UNREAL_ENGINE to the engine root and retry.")
        return False
    print_green(f"Using Unreal engine clang toolchain: {toolchain_bin}")
    os.environ["PATH"] = toolchain_bin + os.pathsep + os.environ["PATH"]
    sysroot = os.path.dirname(toolchain_bin)
    os.environ["CFLAGS"] = (os.environ.get("CFLAGS", "")
                            + f" --sysroot={sysroot}").strip()
    os.environ["CXXFLAGS"] = (os.environ.get("CXXFLAGS", "")
                              + f" --sysroot={sysroot} -stdlib=libc++").strip()

    out_dir = os.path.join('..', 'out', 'linux', 'release' if release else 'debug')
    root_dir = os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' )
    rive_libraries_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Libraries')

    delete_archives(os.path.join(root_dir, out_dir), ".a")
    delete_archives(os.path.join(rive_libraries_path, 'Linux'), ".a", release)

    # --no-lto: LTO strips the gaussian integral tables, which only Unreal reads.
    # --with-pic: these link into Unreal's .so modules.
    linux_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "linux --no-lto --with-pic", targets + test_targets if should_build_tests else targets, os="linux")
    if not linux_pass.try_build():
        print_red("Exiting due to errors...")
        return False
    
    os.chdir(out_dir)
    print_green(f'Built in {os.getcwd()}')

    if not args.no_build:
        print_green('Copying Linux libs')
        copy_files(os.getcwd(), os.path.join(rive_libraries_path, 'Linux'), ".a", release)
        if should_build_tests:
            gm_libraries_path = os.path.join(gms_directory, 'Source', 'ThirdParty', 'GMLibrary', 'Libraries', "Linux")
            copy_files(os.getcwd(), gm_libraries_path, ".a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
    return True

def find_plugin_root(destination, stop_at):
    """The plugin a staging destination belongs to: the nearest parent with a .uplugin."""
    current = os.path.abspath(destination)
    stop_at = os.path.abspath(stop_at)
    while current.startswith(stop_at) and current != stop_at:
        if glob.glob(os.path.join(current, "*.uplugin")):
            return current
        current = os.path.dirname(current)
    return None

def link_plugin(plugin_root):
    """Link a plugin into the project's Plugins folder, where UBT discovers it.

    Replaces only a placeholder holding nothing but files named 'empty'.
    """
    name = os.path.basename(plugin_root)
    link = os.path.abspath(os.path.join(script_directory, "..", "..", "..", name))

    # The .uplugin only resolves through the link.
    if os.path.isdir(link) and glob.glob(os.path.join(link, "*.uplugin")):
        return True

    if os.path.lexists(link):
        # Removing a link removes the link, not what it points at.
        is_link = os.path.islink(link) or getattr(os.path, "isjunction",
                                                  lambda p: False)(link)
        if is_link:
            os.rmdir(link) if os.path.isdir(link) else os.unlink(link)
        else:
            real = [os.path.join(root, f)
                    for root, _, files in os.walk(link)
                    for f in files if f != "empty"]
            if real:
                print_red(f"ERROR: {link} holds real content ({real[0]}), "
                          "refusing to replace it")
                return False
            shutil.rmtree(link, onerror=remove_readonly)

    print_green(f"Linking {name} -> {plugin_root}")
    if sys.platform.startswith('win32'):
        # A junction needs no elevation.
        subprocess.check_call(["cmd", "/c", "mklink", "/J", link, plugin_root],
                              stdout=subprocess.DEVNULL)
    else:
        os.symlink(plugin_root, link)
    return True

def do_external(rive_runtime_path, release):
    """Build the directory --external_path names and stage what it produces.

    The --external_* options carry everything specific to that build.
    """
    if not args.external_path:
        print_red("ERROR: the External target requires --external_path")
        return False

    external_path = os.path.abspath(args.external_path)
    if not os.path.exists(os.path.join(external_path, "premake5.lua")):
        print_red(f"ERROR: no premake5.lua in {external_path}, "
                  "--external_path must name a directory that can be built")
        return False

    # The runtime plugin takes whatever the caller did not route to the tests.
    test_names = test_targets + [name for name in
                                 args.external_extra_test_libs.split(',') if name]
    rive_names = [name for name in targets if name not in test_names]

    copies = []
    if args.external_rive_libs:
        copies.append((os.path.join(external_path, args.external_rive_libs), rive_names))
    if args.external_test_libs:
        copies.append((os.path.join(external_path, args.external_test_libs), test_names))

    # Each destination names the plugin it is inside of.
    for destination, _ in copies:
        plugin_root = find_plugin_root(destination, external_path)
        if plugin_root is None:
            print_red(f"ERROR: no plugin owns {destination} -- "
                      "no .uplugin in any directory above it")
            return False
        if not link_plugin(plugin_root):
            return False

    # targets is None: build everything this premake defines.
    external_pass = CompilePass(rive_runtime_path, external_path, args.external_out,
                                release, args.external_build_args, None,
                                use_default_args=False)
    if not external_pass.try_build():
        print_red("Exiting due to errors...")
        return False

    if args.no_build:
        return True

    # try_build leaves us in external_path, which external_out is relative to.
    out_dir = os.path.abspath(args.external_out)
    print_green(f'Built in {out_dir}')

    # premake prefixes every library with 'lib'. A target this build was told to
    # leave out has none, so skip it, but say which.
    def built(names):
        present, absent = [], []
        for name in names:
            (present if os.path.exists(os.path.join(
                out_dir, 'lib' + name + args.external_lib_ext)) else absent
             ).append('lib' + name)
        return present, absent

    for destination, names in copies:
        present, absent = built(names)
        print_green(f'Copying {len(present)} libraries to {destination}')
        if absent:
            print_green(f'  this build produced no {", ".join(absent)}')
            for name in absent:
                stale_path = os.path.join(destination, name + args.external_lib_ext)
                if os.path.exists(stale_path):
                    os.remove(stale_path)
        copy_files(out_dir, destination, args.external_lib_ext, release, False, present)

    return True

def do_android(rive_runtime_path, release):
    if args.release_only and not release:
        return True
    
    should_build_tests = args.build_rive_tests and release

    out_dir = os.path.join('..', 'out', 'android', 'release' if release else 'debug')
    root_dir = os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' )
    rive_libraries_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Libraries')

    delete_archives(os.path.join(root_dir, out_dir), ".a")
    delete_archives(os.path.join(rive_libraries_path, 'Android'), ".a", release)

    # arch=arm64 is chosen for you in build_rive.sh because type is android
    android_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "android", targets + test_targets if should_build_tests else targets, android_api="31")
    if not android_pass.try_build():
        print_red("Exiting due to errors...")
        return False

    os.chdir(out_dir)
    print_green(f'Built in {os.getcwd()}')

    if not args.no_build:
        print_green('Copying Android libs')
        copy_files(os.getcwd(), os.path.join(rive_libraries_path, 'Android'), ".a", release)
        if should_build_tests:
            gm_libraries_path = os.path.join(gms_directory, 'Source', 'ThirdParty', 'GMLibrary', 'Libraries', "Android")
            copy_files(os.getcwd(), gm_libraries_path, ".a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
    return True


def do_windows(rive_runtime_path, release):
    if args.release_only and not release:
        return True

    should_build_tests = args.build_rive_tests and release

    out_dir = os.path.join('..', 'out', 'windows', 'release' if release else 'debug')

    root_dir = os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' )
    rive_libraries_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Libraries')

    delete_archives(os.path.join(root_dir, out_dir), ".lib")
    delete_archives(os.path.join(rive_libraries_path, 'Win64'), ".lib", release)

    windows_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "", targets + test_targets if should_build_tests else targets, os="windows")
    if not windows_pass.try_build():
        print_red("Exiting due to errors...")
        return False
    os.chdir(out_dir)
    print_green(f'Built in {os.getcwd()}')
    # end build

    if not args.no_build:
        print_green('Copying Windows')
        copy_files(os.getcwd(), os.path.join(rive_libraries_path, 'Win64'), ".lib", release)
        if should_build_tests:
            gm_libraries_path = os.path.join(gms_directory, 'Source', 'ThirdParty', 'GMLibrary', 'Libraries', "x64", "Release")
            copy_files(os.getcwd(), gm_libraries_path, ".lib", True, False, ['gms', 'goldens', 'player', 'tools_common'])
    
    return True

def do_ios(rive_runtime_path, release):
    if args.release_only and not release:
        return True
    
    should_build_tests = args.build_rive_tests and release

    root_dir = os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' )
    build_dirs = {}
    rive_libraries_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Libraries')

    delete_archives(os.path.join(root_dir, '..', 'out', 'ios', 'release' if release else 'debug'), ".a")
    delete_archives(os.path.join(root_dir, '..', 'out', 'ios_sim', 'release' if release else 'debug'), ".a")
    delete_archives(os.path.join(rive_libraries_path, 'IOS'), ".a", release)

    print_green('Building iOS')
    out_dir = os.path.join('..', 'out', 'ios', 'release' if release else 'debug')
    system_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "ios", targets + test_targets if should_build_tests else targets, variant="system")
    if not system_pass.try_build():
        print_red("Exiting due to errors...")
        return False

    os.chdir(out_dir)
    build_dirs['ios'] = os.getcwd()

    print_green('Building iOS Simulator')
    out_dir = os.path.join('..', 'out', 'ios_sim', 'release' if release else 'debug')
    os.chdir(os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' ))
    emulator_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "ios", targets + test_targets if should_build_tests else targets, variant="emulator")
    if not emulator_pass.try_build():
        print_red("Exiting due to errors...")
        return False

    os.chdir(out_dir)
    build_dirs['ios_sim'] = os.getcwd()

    # we need to rename all ios simulator to .sim.a
    for root, _, files in os.walk(build_dirs['ios_sim']):
        for file in files:
            if file.endswith('.a') and not '.sim.' in file:
                old_file = os.path.join(root, file)
                new_file = f'{file[:-2]}.sim.a'
                new_file = os.path.join(root, new_file)
                if os.path.exists(new_file):
                    os.replace(old_file, new_file)
                else:
                    os.rename(old_file, new_file)

    os.chdir(rive_runtime_path)
    print_green(f'Built in {build_dirs}')

    if not args.no_build:
        print_green('Copying iOS and iOS simulator')
        copy_files(build_dirs['ios'], os.path.join(rive_libraries_path, 'IOS'), ".a", release)
        copy_files(build_dirs['ios_sim'], os.path.join(rive_libraries_path, 'IOS'), ".sim.a", release)
        if should_build_tests:
            gm_libraries_path = os.path.join(gms_directory, 'Source', 'ThirdParty', 'GMLibrary', 'Libraries', "iOS")
            copy_files(build_dirs['ios'], gm_libraries_path, ".a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
            copy_files(build_dirs['ios_sim'], gm_libraries_path, ".sim.a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
    
    return True


def do_mac(rive_runtime_path, release):
    if args.release_only and not release:
        return True
    
    should_build_tests = args.build_rive_tests and release

    build_dirs = {}

    # we currently don't use fat libs, otherwise we could use this for macOS
    # build_fat = False
    # if build_fat:
    #     execute_command(f'{command} --arch=universal --out=out/universal')
    #     os.chdir(os.path.join('..', 'out', 'universal'))
    #     build_dirs['universal'] = os.getcwd()
    #     execute_command('make')
    # else:


    root_dir = os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' )
    rive_libraries_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Libraries')

    delete_archives(os.path.join(root_dir, '..', 'out', 'mac', 'x64', 'release' if release else 'debug'), ".a")
    delete_archives(os.path.join(root_dir, '..', 'out', 'mac', 'arm64', 'release' if release else 'debug'), ".a")
    delete_archives(os.path.join(rive_libraries_path, 'Mac', 'Intel'), ".a", release)
    delete_archives(os.path.join(rive_libraries_path, 'Mac', 'Mac'), ".a", release)

    print_green('Building macOS x64')
    out_dir = os.path.join('..', 'out', 'mac', 'x64', 'release' if release else 'debug')
    x64_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "", targets + test_targets if should_build_tests else targets, os="macosx", arch="x64")
    if not x64_pass.try_build():
        print_red("Exiting due to errors...")
        return False
    os.chdir(out_dir)
    build_dirs['mac_x64'] = os.getcwd()
    print_green('Building macOS arm64')

    out_dir = os.path.join('..', 'out', 'mac', 'arm64', 'release' if release else 'debug')
    os.chdir(os.path.join(rive_runtime_path, 'tests' if should_build_tests else 'renderer' ))
    arm64_pass = CompilePass(rive_runtime_path, root_dir, out_dir, release, "", targets + test_targets if should_build_tests else targets, os="macosx", arch="arm64")
    if not arm64_pass.try_build():
        print_red("Exiting due to errors...")
        return False
    os.chdir(out_dir)
    build_dirs['mac_arm64'] = os.getcwd()

    os.chdir(rive_runtime_path)
    print_green(f'Built in {build_dirs}')

    if not args.no_build:
        print_green('Copying macOS x64')
        copy_files(build_dirs['mac_x64'], os.path.join(rive_libraries_path, 'Mac', 'Intel'), ".a", release)
        copy_files(build_dirs['mac_arm64'], os.path.join(rive_libraries_path, 'Mac', 'Mac'), ".a", release)
        if should_build_tests:
            gm_libraries_path = os.path.join(gms_directory, 'Source', 'ThirdParty', 'GMLibrary', 'Libraries', "Mac")
            copy_files(build_dirs['mac_arm64'], os.path.join(gm_libraries_path, "arm"), ".a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
            copy_files(build_dirs['mac_x64'], os.path.join(gm_libraries_path, "x64"), ".a", True, False, ['libgms', 'libgoldens', 'libplayer', 'libtools_common'])
    
    return True

def clean_build_artifacts():
    print_green("Cleaning build output directories...")
    for path in clean_paths:
        abs_path = os.path.abspath(path)
        if os.path.exists(abs_path):
            print(f"Removing {abs_path}")
            shutil.rmtree(abs_path, onerror=remove_readonly)
        else:
            print(f"Path does not exist: {abs_path}")

def copy_files(src, dst, extension, is_release, should_rename = True, files_to_copy = None):
     # Ensure the source directory exists
    if not os.path.exists(src):
        print_red(f"The source directory {src} does not exist.")
        return
    
    dst = os.path.abspath(dst)
    src = os.path.abspath(src)

    os.makedirs(dst, exist_ok=True)

    files = os.listdir(src)

    if files_to_copy is not None:
        files_to_copy = [f + extension for f in files_to_copy]
    else:
        files_to_copy = [f for f in files if f.endswith(extension)]
    for file_name in files_to_copy:
        src_path = os.path.join(src, file_name)
        # ensure all libs are prefixed with "rive_" on non-darwin / apple platforms
        if not sys.platform.startswith("darwin") and not file_name.startswith("rive") and not "luau" in file_name and not 'Android' in dst and should_rename:
            file_name = f'rive_{file_name}'

        dest_path = os.path.join(dst, file_name if is_release else file_name.replace(extension, f'_d{extension}'))
        os.makedirs(os.path.dirname(dest_path), exist_ok=True)
        shutil.copy2(src_path, dest_path)

def delete_archives(directory, extension, is_release=None):
    if args.no_build or not os.path.isdir(directory):
        return

    debug_pattern = re.compile(r'_d(\.sim)?' + re.escape(extension) + '$')
    for file_name in os.listdir(directory):
        if not file_name.endswith(extension):
            continue
        if is_release is not None and bool(debug_pattern.search(file_name)) == is_release:
            continue
        path = os.path.join(directory, file_name)
        print(f"Removing {path}")
        os.remove(path)

def remove_readonly(func, path, exc_info):
    os.chmod(path, stat.S_IWRITE)
    func(path)

def get_shader_include_arch():
    if sys.platform.startswith('win32'):
        return 'windows'
    elif sys.platform.startswith('darwin'):
        return 'mac/x64'
    elif sys.platform.startswith('linux'):
        return 'linux'
    else:
        raise Exception(f"Unsupported platform: {sys.platform}")

def copy_includes(rive_runtime_path):

    try:
        shader_arch = PlatformBuildTypes.to_shader_arch(args.platforms[0])
    except (IndexError, ValueError):
        shader_arch = get_shader_include_arch()

    print_green('Copying rive includes...')
    rive_constant_include_src = os.path.join(rive_runtime_path, "renderer", "src", "shaders", "constants.glsl")
    rive_flush_uniforms_include_src = os.path.join(rive_runtime_path, "renderer", "src", "shaders", "flush_uniforms.glsl")
    rive_includes_path = os.path.join(rive_runtime_path, 'include')
    tests_includes_path = os.path.join(rive_runtime_path, 'tests')
    gm_includes_path = os.path.join(tests_includes_path, 'gm' )
    goldens_includes_path = os.path.join(tests_includes_path, 'goldens')
    player_includes_path = os.path.join(tests_includes_path, 'player')
    common_includes_path = os.path.join(tests_includes_path, 'common')
    rive_pls_includes_path = os.path.join(rive_runtime_path, 'renderer', 'include')
    rive_shaders_includes_path = os.path.join(rive_runtime_path, 'out', shader_arch, 'release', "include")
    rive_shader_source_path = os.path.join(rive_runtime_path, 'renderer', 'src', 'shaders', "unreal")
    rive_decoders_includes_path = os.path.join(rive_runtime_path, 'decoders', 'include')
    target_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Includes')
    gm_target_path = os.path.join(target_path, 'gm' )
    goldens_target_path = os.path.join(target_path, 'goldens')
    player_target_path = os.path.join(target_path, 'player')
    common_target_path = os.path.join(target_path, 'common')
    shaders_target_path = os.path.join(script_directory, '..', '..', 'Source', 'ThirdParty', 'RiveLibrary', 'Includes', "rive")
    rive_shader_source_target_path = os.path.join(script_directory, '..', '..', 'Shaders', 'Private', 'Rive')
    rive_flush_uniforms_include_target_path = os.path.join(shaders_target_path, "shaders", "flush_uniforms.glsl")
    rive_constants_include_target_path = os.path.join(shaders_target_path, "shaders", "constants.glsl")
    generated_shader_path = os.path.join(script_directory, '..', '..', 'Shaders', 'Private', 'Rive', 'Generated')
    generated_shader_ush_path = os.path.join(rive_shaders_includes_path, "generated", "shaders")

    if os.path.exists(target_path):
        shutil.rmtree(target_path, onerror=remove_readonly)

    if os.path.exists(generated_shader_path):
        shutil.rmtree(generated_shader_path, onerror=remove_readonly)

    # delete and re create generated shader path to clear it
    os.makedirs(generated_shader_path)
    os.makedirs(os.path.dirname(rive_constants_include_target_path), exist_ok=True)
    os.makedirs(os.path.dirname(gm_target_path), exist_ok=True)
    os.makedirs(os.path.dirname(goldens_target_path), exist_ok=True)
    os.makedirs(os.path.dirname(player_target_path), exist_ok=True)
    os.makedirs(os.path.dirname(common_target_path), exist_ok=True)
    shutil.copyfile(rive_flush_uniforms_include_src, rive_flush_uniforms_include_target_path)
    shutil.copyfile(rive_constant_include_src, rive_constants_include_target_path)

    shutil.copytree(rive_includes_path, target_path, dirs_exist_ok=True)
    shutil.copytree(gm_includes_path, gm_target_path, dirs_exist_ok=True)
    shutil.copytree(goldens_includes_path, goldens_target_path, dirs_exist_ok=True)
    shutil.copytree(player_includes_path, player_target_path, dirs_exist_ok=True)
    shutil.copytree(common_includes_path, common_target_path, dirs_exist_ok=True)
    shutil.copytree(rive_pls_includes_path, target_path, dirs_exist_ok=True)
    shutil.copytree(rive_decoders_includes_path, target_path, dirs_exist_ok=True)
    shutil.copytree(rive_shader_source_path, rive_shader_source_target_path, dirs_exist_ok=True)

    shutil.copytree(rive_shaders_includes_path, shaders_target_path, ignore=shutil.ignore_patterns('*.minified.*'),dirs_exist_ok=True)
    for basename in os.listdir(generated_shader_ush_path):
        if 'minified' in basename:
            pathname = os.path.join(generated_shader_ush_path, basename)
            if os.path.isfile(pathname):
                root, ext = os.path.splitext(basename)
                if ext == '.glsl':
                    ush_basename = root + '.ush'
                else:
                    ush_basename = root + ext + '.ush'
                ush_path = os.path.join(generated_shader_path, ush_basename)
                shutil.copyfile(pathname, ush_path)

if __name__ == '__main__':
    if args.rive_runtime_path:
        main(Path(args.rive_runtime_path).absolute().resolve())
    else:
        mono_runtime_directory = Path(__file__)
        mono_runtime_directory = mono_runtime_directory.joinpath("../../../../../../runtime").absolute().resolve()
        main(str(mono_runtime_directory))
