import re,sys
D="/root/lav/wdk/microsoft.windows.sdk.cpp/c/Include/10.0.28000.0/"
files=[D+"um/d3d12.h",D+"shared/dxgi.h",D+"um/d3dcommon.h"]
want=["ID3D12DeviceVtbl","ID3D12GraphicsCommandListVtbl","ID3D12CommandQueueVtbl","ID3D12CommandAllocatorVtbl","ID3D12FenceVtbl","ID3D12ResourceVtbl","ID3D12DescriptorHeapVtbl","ID3D12PipelineStateVtbl","ID3D12RootSignatureVtbl","IDXGIFactory1Vtbl","IDXGIAdapter1Vtbl","ID3D10BlobVtbl"]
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
