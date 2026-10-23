// Offline installed-build audit; never loads the game DLL as executable code.
#include <Windows.h>
#include <dia2.h>
#include <wrl/client.h>
#include <iostream>
#include <string>
using Microsoft::WRL::ComPtr;
int wmain(int argc,wchar_t** argv){
    if(argc!=3&&argc!=4)return 2;
    CoInitialize(nullptr);
    auto dll=LoadLibraryW(argv[1]);if(!dll)return 3;
    auto get=reinterpret_cast<HRESULT(WINAPI*)(REFCLSID,REFIID,void**)>(GetProcAddress(dll,"DllGetClassObject"));
    ComPtr<IClassFactory> factory;ComPtr<IDiaDataSource> source;
    if(!get||FAILED(get(__uuidof(DiaSource),IID_PPV_ARGS(&factory)))||FAILED(factory->CreateInstance(nullptr,IID_PPV_ARGS(&source))))return 4;
    if(FAILED(source->loadDataFromPdb(argv[2])))return 5;
    ComPtr<IDiaSession> session;source->openSession(&session);ComPtr<IDiaSymbol> global;session->get_globalScope(&global);
    GUID guid{};DWORD age=0;wchar_t guidText[40]{};global->get_guid(&guid);global->get_age(&age);StringFromGUID2(guid,guidText,40);
    std::wcout<<L"pdbGuid="<<guidText<<L" age="<<age<<L"\n";
    ComPtr<IDiaEnumSymbols> symbols;global->findChildren(SymTagNull,argc==4?argv[3]:L"ScreenSpaceShadows*",nsfRegularExpression,&symbols);
    ComPtr<IDiaSymbol> symbol;ULONG count=0;
    while(symbols&&SUCCEEDED(symbols->Next(1,&symbol,&count))&&count){
        BSTR name=nullptr;DWORD rva=0,tag=0;ULONGLONG size=0;symbol->get_name(&name);symbol->get_relativeVirtualAddress(&rva);symbol->get_symTag(&tag);symbol->get_length(&size);
        std::wcout<<L"symbol "<<name<<L" tag="<<tag<<L" rva="<<std::hex<<rva<<L" size="<<size<<std::dec<<L"\n";SysFreeString(name);
        if(tag==SymTagUDT){ComPtr<IDiaEnumSymbols> children;symbol->findChildren(SymTagData,nullptr,nsNone,&children);ComPtr<IDiaSymbol> child;ULONG n;
            while(children&&SUCCEEDED(children->Next(1,&child,&n))&&n){LONG off=0;child->get_name(&name);child->get_offset(&off);std::wcout<<L" member "<<name<<L" offset="<<off<<L"\n";SysFreeString(name);child.Reset();}}
        symbol.Reset();
    }
    return 0;
}
