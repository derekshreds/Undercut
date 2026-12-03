"""Build the standalone JUCE VST3 host in a user-specified scratch directory."""
import argparse
from pathlib import Path
import subprocess
import shutil

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('juce',type=Path,help='Existing JUCE 8 source checkout')
p.add_argument('scratch',type=Path,help='New directory for host project and build')
args=p.parse_args()
cmake=shutil.which("cmake")
if not cmake:
    bundled=Path(__file__).resolve().parents[3]/"build/tools/cmake/data/bin/cmake"
    if not bundled.is_file():
        raise SystemExit("Install CMake or put it on PATH")
    cmake=str(bundled)
scratch=args.scratch.resolve()
scratch.mkdir(parents=True,exist_ok=False)
host=Path(__file__).resolve().with_name('adrc_host.cpp')
(scratch/'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.22)
project(AdrcVstHost VERSION 1.0 LANGUAGES C CXX)
add_subdirectory("{args.juce.resolve().as_posix()}" JUCE EXCLUDE_FROM_ALL)
juce_add_console_app(adrc_host PRODUCT_NAME adrc_host)
target_sources(adrc_host PRIVATE "{host.as_posix()}")
target_compile_features(adrc_host PRIVATE cxx_std_17)
target_compile_definitions(adrc_host PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(adrc_host PRIVATE juce::juce_audio_processors)
''')
subprocess.run([cmake,'-S',scratch,'-B',scratch/'build','-DCMAKE_BUILD_TYPE=Release'],check=True)
subprocess.run([cmake,'--build',scratch/'build','--config','Release','--target','adrc_host'],check=True)
