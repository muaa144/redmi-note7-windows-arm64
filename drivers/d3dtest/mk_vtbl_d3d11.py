import re,sys
D="/root/lav/wdk/microsoft.windows.sdk.cpp/c/Include/10.0.28000.0/"
files=[D+"um/d3d11.h",D+"shared/dxgi.h",D+"um/d3dcommon.h"]
want=["ID3D11DeviceVtbl","ID3D11DeviceContextVtbl","ID3D11Texture2DVtbl","IDXGISurfaceVtbl","IDXGISurface1Vtbl","IDXGIFactory1Vtbl","IDXGIAdapter1Vtbl","IDXGIResourceVtbl"]
txt=""
for f in files:
    try: txt+=open(f,encoding="latin-1").read()+"\n"
    except Exception as e: print("cannot read",f,e,file=sys.stderr)
out=[]
for w in want:
    m=re.search(r"typedef struct "+w+r"\s*\{(.*?)\n\s*\}\s*"+w+r"\s*;",txt,re.S)
    if not m: out.append("# %s NOT FOUND"%w); continue
    body=m.group(1)
    body=re.sub(r"#if !defined\(_WIN32\).*?#else(.*?)#endif",r"\1",body,flags=re.S)  # keep the _WIN32 (C) form
    names=re.findall(r"\(\s*STDMETHODCALLTYPE\s*\*\s*(\w+)\s*\)",body)
    out.append("# %s"%w)
    for i,n in enumerate(names): out.append("%d %s"%(i,n))
    out.append("")
open(sys.argv[1],"w",newline="\n").write("\n".join(out))
print("\n".join(out))
