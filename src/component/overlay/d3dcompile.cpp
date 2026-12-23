// ImGui's DX12 backend calls D3DCompile directly. Loading the compiler on first use
// keeps it out of this DLL's import table, so it can't stop the game from starting.
#include <windows.h>
#include <d3dcompiler.h>
#undef D3DCompile
extern "C" HRESULT WINAPI D3DCompile(LPCVOID src,SIZE_T size,LPCSTR name,const D3D_SHADER_MACRO* defines,ID3DInclude* include,LPCSTR entry,LPCSTR target,UINT f1,UINT f2,ID3DBlob** code,ID3DBlob** errors)
{
    static const auto fn=[]{HMODULE m=LoadLibraryA("d3dcompiler_47.dll");return m?reinterpret_cast<decltype(&D3DCompile)>(reinterpret_cast<void*>(GetProcAddress(m,"D3DCompile"))):nullptr;}();
    return fn?fn(src,size,name,defines,include,entry,target,f1,f2,code,errors):E_NOINTERFACE;
}
