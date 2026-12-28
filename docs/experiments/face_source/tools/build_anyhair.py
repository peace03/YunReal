"""Builds AnyHair's native library (Apache-2.0) from its source with MSVC, without oneTBB. python -I build_anyhair.py <anyhair source> <out dir>"""
import os, re, subprocess, sys

src, out = sys.argv[1:3]; os.makedirs(out, exist_ok=True)
vs = subprocess.check_output([os.environ["ProgramFiles(x86)"] + "/Microsoft Visual Studio/Installer/vswhere.exe", "-latest", "-products", "*", "-property", "installationPath"], text=True).strip()
names = re.findall(r"src/(\S+\.cpp)", open(src + "/native/CMakeLists.txt").read()); bat = out + "/b.bat"
open(bat, "w").write('@echo off\ncall "%s\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\ncd /d "%s"\ncl /nologo /MP6 /std:c++20 /O2 /EHsc /MD /LD /DNDEBUG /DMTG_BUILD_DLL /DMTG_BUILD_CARDS_V2 /DMTG_WLR_SEPARATE_TU /I"%s/native/include" %s /link /OUT:any_hair_core.dll\n' % (vs, out, src, " ".join('"%s/native/src/%s"' % (src, n) for n in names)))
sys.exit(subprocess.call(["cmd", "/d", "/c", bat.replace("/", "\\")]))
