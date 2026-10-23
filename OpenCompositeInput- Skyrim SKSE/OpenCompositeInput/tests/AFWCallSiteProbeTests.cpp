#define NOMINMAX
#include "../src/AFWCallSiteProbe.h"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <type_traits>

namespace probe=afw_call_site;
unsigned checks=0;
void Check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
static_assert(std::is_trivially_copyable_v<probe::Record>);
static_assert(noexcept(probe::CaptureCallSite()));
static_assert(probe::MaxFrames==24&&probe::ModuleNameCapacity==96);

volatile LONG recursionReceipt=0;
__declspec(noinline) probe::Record DeepCapture(unsigned depth){
    if(!depth)return probe::CaptureCallSite();
    auto result=DeepCapture(depth-1);
    // An observable operation AFTER the call prevents tail-call elimination.
    ::InterlockedIncrement(&recursionReceipt);
    return result;
}
void CheckFrame(const probe::Frame& frame){
    Check(frame.module.back()==0,"module name lacks bounded terminator");
    bool ended=false;
    for(char c:frame.module){
        if(!c){ended=true;continue;}
        Check(!ended,"module string contains trailing bytes after terminator");
        Check(c>=32&&c<=126,"module name contains non-ASCII/control character");
        Check(c!='/'&&c!='\\',"full path leaked instead of module basename");
    }
    Check(frame.module[0]!=0,"recovered frame has no explicit module label");
    if(!(frame.flags&probe::ModuleResolved))Check(frame.rva==0,"unresolved frame exposes a raw address as RVA");
}
int main()try{
    probe::Frame frame;
    const wchar_t path[]=L"C:\\private\\folder\\Module Name.dll";
    probe::detail::ModuleBasename(frame,path,std::size(path)-1);
    Check(!std::strcmp(frame.module.data(),"Module Name.dll"),"basename extraction incorrect");CheckFrame(frame);
    frame={};const wchar_t unixPath[]=L"/private/folder/other.dll";
    probe::detail::ModuleBasename(frame,unixPath,std::size(unixPath)-1);
    Check(!std::strcmp(frame.module.data(),"other.dll"),"slash basename extraction incorrect");
    frame={};const wchar_t unsafeName[]{L'C',L':',L'\\',L'm',0x00e9,L'\n',L'.',L'd',L'l',L'l'};
    probe::detail::ModuleBasename(frame,unsafeName,std::size(unsafeName));
    Check(!std::strcmp(frame.module.data(),"m??.dll"),"non-ASCII/control sanitization incorrect");
    Check(frame.flags&probe::ModuleNameSanitized,"sanitization was not flagged");CheckFrame(frame);
    frame={};std::array<wchar_t,160> longName{};longName.fill(L'a');
    probe::detail::ModuleBasename(frame,longName.data(),longName.size());
    Check(std::strlen(frame.module.data())==95,"long basename not bounded at95 characters");
    Check(frame.flags&probe::ModuleNameTruncated,"long basename truncation not flagged");CheckFrame(frame);
    frame={};probe::detail::ModuleBasename(frame,nullptr,0);
    Check(frame.flags&probe::ModuleNameQueryFailed,"missing name not explicitly flagged");CheckFrame(frame);
    frame={};const wchar_t directory[]=L"C:\\folder\\";
    probe::detail::ModuleBasename(frame,directory,std::size(directory)-1);
    Check(frame.flags&probe::ModuleNameQueryFailed,"directory tail mistaken for module basename");
    const auto unknown=probe::detail::DescribeFrame(reinterpret_cast<const void*>(std::uintptr_t{1}));
    Check(unknown.flags&probe::ModuleLookupFailed,"unmapped address was not explicit unknown");CheckFrame(unknown);
    const auto nullFrame=probe::detail::DescribeFrame(nullptr);
    Check(nullFrame.flags&probe::ModuleLookupFailed,"null address was not explicit unknown");CheckFrame(nullFrame);
    const auto local=probe::detail::DescribeFrame(reinterpret_cast<const void*>(&DeepCapture));CheckFrame(local);
    Check(local.flags&probe::ModuleResolved,"executable module address not resolved");
    Check(local.rva==reinterpret_cast<std::uintptr_t>(&DeepCapture)-reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr)),
        "executable relative offset incorrect");
    const auto normal=probe::CaptureCallSite();
    Check(normal.version==1,"record version incorrect");
    Check(normal.recoveredFrameCount>0&&normal.recoveredFrameCount<=24,"normal stack count invalid");
    Check(normal.resolvedFrameCount>0&&normal.resolvedFrameCount<=normal.recoveredFrameCount,"resolved frame count invalid");
    Check(!(normal.flags&probe::CaptureEmpty),"nonempty capture flagged empty");
    for(uint32_t i=0;i<normal.recoveredFrameCount;++i)CheckFrame(normal.frames[i]);
    Check(!std::strcmp(normal.frames[0].module.data(),local.module.data()),"first recovered caller not in executable module");
    const auto deep=DeepCapture(40);
    Check(recursionReceipt==40,"recursion fixture optimized away");
    Check(deep.recoveredFrameCount==24,"deep stack not bounded at24");
    Check(deep.flags&probe::StackTruncated,"deep stack truncation not reported");
    for(uint32_t i=0;i<deep.recoveredFrameCount;++i)CheckFrame(deep.frames[i]);
    for(uint32_t i=normal.recoveredFrameCount;i<24;++i){
        Check(normal.frames[i].flags==0&&normal.frames[i].rva==0&&normal.frames[i].module[0]==0,"unused record slot not zeroed");
    }
    std::cout<<"PASS CallSiteProbe "<<checks<<" checks; recovered="<<normal.recoveredFrameCount
        <<" resolved="<<normal.resolvedFrameCount<<" deep="<<deep.recoveredFrameCount<<'\n';return 0;
}catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
