import argparse
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import urllib.request

from native_editor_smoke import wait_ready


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--disposable-editor",required=True,type=Path)
    opts=parser.parse_args()
    app=opts.disposable_editor.resolve(strict=True)
    assert app.is_file()
    tests=Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix="minions-native-export-diagnostics-") as tmp:
        root=Path(tmp)
        with socket.socket(socket.AF_INET,socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1",0))
            port=sock.getsockname()[1]
        env=os.environ.copy()
        env.pop("MINEIMATOR_MCP_TOKEN",None)
        env["NO_PROXY"]=env["no_proxy"]="127.0.0.1,localhost"
        env["ALSOFT_DRIVERS"]="null"
        profile=root/"profile"
        dirs={"HOME":profile,"USERPROFILE":profile,"APPDATA":profile/"AppData"/"Roaming",
              "LOCALAPPDATA":profile/"AppData"/"Local","XDG_CONFIG_HOME":profile/"config",
              "XDG_DATA_HOME":profile/"data","XDG_CACHE_HOME":profile/"cache",
              "TMP":root/"tmp","TEMP":root/"tmp"}
        env["HOMEDRIVE"],env["HOMEPATH"]=os.path.splitdrive(str(profile))
        for var,path in dirs.items():
            path.mkdir(parents=True,exist_ok=True)
            env[var]=str(path)
        url=f"http://127.0.0.1:{port}"
        opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
        log=root/"editor.log"
        native_log=app.parent/"logs"/"latest.log"
        with log.open("wb") as output:
            proc=subprocess.Popen([str(app),"--gfx","d3d","--mcp-port",str(port),"--verbose-logs"],
                cwd=app.parent,env=env,stdout=output,stderr=subprocess.STDOUT)
            try:
                wait_ready(proc,opener,url,port,240)
                subprocess.run([sys.executable,str(tests/"mcp_export_diagnostics.py"),"--disposable-editor",str(port)],
                    env=env,check=True,timeout=240)
                assert proc.poll() is None,proc.returncode
                native=native_log.read_text(encoding="utf-8",errors="replace")
                assert "Graphics API: D3D11" in native and "Resources loaded" in native,native[-4000:]
                assert not any(marker in native for marker in ("Debug mode enabled","No cache found for shader",
                    "Could not open shader cache","Compiling shader_")),native[-4000:]
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=15)
                output.flush()
                for path in (log,native_log):
                    if path.is_file():
                        print(path,flush=True)
                        with path.open("rb") as report:
                            report.seek(max(0,path.stat().st_size-24000))
                            print(report.read().decode("utf-8",errors="replace"),flush=True)
    print("native D3D11 export diagnostic checks passed",flush=True)


if __name__=="__main__":
    main()
