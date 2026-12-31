import argparse
from pathlib import Path
import shutil
import shlex
import subprocess
import tempfile

parser=argparse.ArgumentParser(description="native dependency path contract")
parser.add_argument("--source",required=True,type=Path)
parser.add_argument("--dev-dir",required=True,type=Path)
parser.add_argument("--media-root",required=True,type=Path)
parser.add_argument("--compiler",required=True)
args=parser.parse_args()
source=args.source.resolve()
dev=args.dev_dir.resolve()
kit=args.media_root.resolve()
vendor=source/"External"/"Linux"
other=("libzip.a","libopenal.a","libzstd.a")
media=("libavformat.a","libavcodec.a","libswresample.a","libswscale.a","libavutil.a","libx264.a")
names=set(other+media)
def configure(path,root,success=True):
    result=subprocess.run(["cmake","-S",str(source),"-B",str(path),"-G","Unix Makefiles",
        "-DCMAKE_BUILD_TYPE=Debug","-DDEV_DIR="+str(dev),
        "-DCMAKE_CXX_COMPILER="+args.compiler,"-DMINEIMATOR_MEDIA_ROOT:STRING="+root],
        text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=120)
    assert (result.returncode==0)==success,result.stdout
    return result.stdout
def matching(path,media_dir,header_dir):
    link=(path/"CMakeFiles"/"Mine-imator.dir"/"link.txt").read_text()
    link_args=shlex.split(link)
    found=[str(Path(s).resolve()) for s in link_args if Path(s).name in names]
    expected=[str(vendor/n) for n in other]+[str(media_dir/n) for n in media]
    assert found==expected,(found,expected)
    flags=(path/"CMakeFiles"/"Mine-imator.dir"/"flags.make").read_text()
    assert str(header_dir) in flags,flags
    compiler_flags=[]
    for name in ("CXX_DEFINES","CXX_INCLUDES","CXX_FLAGS"):
        line=next(line for line in flags.splitlines() if line.startswith(name+" ="))
        compiler_flags.extend(shlex.split(line.split("=",1)[1]))
    result=subprocess.run([args.compiler,*compiler_flags,"-M","-x","c++","-"],
        input="#include <libavutil/macros.h>\n",text=True,capture_output=True,timeout=30,check=True)
    fallback=source/"External"/"Sources"/"libavutil"/"avconfig.h"
    generated=kit/"include"/"libavutil"/"avconfig.h"
    expected_config=generated if media_dir==kit/"lib" else fallback
    unexpected_config=fallback if media_dir==kit/"lib" else generated
    assert str(expected_config) in result.stdout and str(unexpected_config) not in result.stdout,result.stdout
    print("native media avconfig dependency",expected_config,flush=True)
    return found
with tempfile.TemporaryDirectory(prefix="media-kit-contract-") as tmp:
    root=Path(tmp)
    configure(root/"default","")
    default_paths=matching(root/"default",vendor,dev/"FFmpeg"/"ffmpeg-5.1.10")
    assert str(kit/"include") not in (root/"default"/"CMakeFiles"/"Mine-imator.dir"/"flags.make").read_text()
    print("native media default archive order and pinned source headers unchanged",flush=True)
    configure(root/"explicit",str(kit))
    matching(root/"explicit",kit/"lib",kit/"include")
    print("native media explicit kit links matching headers and all six archives",flush=True)
    incomplete=root/"incomplete"
    (incomplete/"lib").mkdir(parents=True)
    shutil.copytree(kit/"include",incomplete/"include")
    for name in media:
        if name!="libavcodec.a":
            (incomplete/"lib"/name).symlink_to(kit/"lib"/name)
    error=configure(root/"partial",str(incomplete),False)
    assert str(incomplete/"lib"/"libavcodec.a") in error,error
    for false_value in ("OFF","0","missing-NOTFOUND"):
        error=configure(root/("invalid-"+false_value),false_value,False)
        assert "MINEIMATOR_MEDIA_ROOT must be an existing absolute directory" in error,error
    print("native media explicit incomplete and false-value roots rejected",flush=True)
