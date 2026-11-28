#include "renderdoc_capture.h"
#include "renderdoc_app.h"
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace {
RENDERDOC_API_1_7_0 *api=nullptr;
std::atomic<bool> requested{false},ready{false};
std::filesystem::path output;
std::wstring wide(const char *s){int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,nullptr,0);if(n<=0)return {};std::wstring w(n,0);MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,w.data(),n);w.resize(n-1);return w;}
void retainTwo(){
    std::error_code error;std::vector<std::filesystem::directory_entry> files;
    for(const auto &f:std::filesystem::directory_iterator(output,error)) {
        auto name=f.path().filename().u8string();
        if(name.rfind("native_capture_",0)==0 && f.path().extension()==".rdc" && f.is_regular_file(error))files.push_back(f);
        if(files.size()>64){std::fprintf(stderr,"[RenderDoc] cleanup refused: capture folder exceeds 64 owned files\n");return;}
    }
    std::sort(files.begin(),files.end(),[&](const auto &a,const auto &b){return a.last_write_time(error)>b.last_write_time(error);});
    for(size_t i=2;i<files.size();i++){std::filesystem::remove(files[i].path(),error);if(error)std::fprintf(stderr,"[RenderDoc] old capture cleanup failed: %s\n",error.message().c_str());}
}
}
static void initialize_impl(){
    if(api)return;
    const char *dll=std::getenv("TEMP_RECOMP_RENDERDOC_DLL"),*folder=std::getenv("TEMP_RECOMP_RENDERDOC_DIR");
    if(!dll||!folder)return;
    std::filesystem::path path(wide(dll));output=std::filesystem::path(wide(folder));std::error_code error;
    if(!path.is_absolute()||!output.is_absolute()||!std::filesystem::is_regular_file(path,error)){std::fprintf(stderr,"[RenderDoc] rejected invalid DLL/capture path\n");return;}
    std::filesystem::create_directories(output,error);if(error){std::fprintf(stderr,"[RenderDoc] capture folder unavailable\n");return;}
    HMODULE module=GetModuleHandleW(L"renderdoc.dll");if(!module)module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    auto get=module?reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(module,"RENDERDOC_GetAPI")):nullptr;
    if(!get||!get(eRENDERDOC_API_Version_1_7_0,reinterpret_cast<void **>(&api))){std::fprintf(stderr,"[RenderDoc] API unavailable, error=%lu\n",GetLastError());api=nullptr;return;}
    api->SetCaptureKeys(nullptr,0);api->SetFocusToggleKeys(nullptr,0);api->MaskOverlayBits(0,0);
    api->SetCaptureOptionU32(eRENDERDOC_Option_RefAllResources,0);
    auto prefix=(output/"native_capture").u8string();api->SetCaptureFilePathTemplate(prefix.c_str());
    ready.store(true,std::memory_order_release);
    std::fprintf(stderr,"[RenderDoc] optional native-device capture ready; F9 captures one full frame, latest two files retained\n");
}
void renderdoc_initialize(){try{initialize_impl();}catch(const std::exception &e){std::fprintf(stderr,"[RenderDoc] initialization error: %s\n",e.what());}}
void renderdoc_request(){if(ready.load(std::memory_order_acquire))requested.store(true,std::memory_order_release);}
RenderdocCapture::~RenderdocCapture(){if(active&&api)api->DiscardFrameCapture(device,nullptr);}
std::string RenderdocCapture::boundary(uint64_t completedFrame){
    if(!api)return {};
    std::string message;
    if(active){
        bool ok=api->EndFrameCapture(device,nullptr)!=0;active=false;
        if(ok){
            uint32_t count=api->GetNumCaptures(),n=0;
            if(count && api->GetCapture(count-1,nullptr,&n,nullptr) && n>0&&n<8192){
                std::vector<char> path(n+1,0);if(api->GetCapture(count-1,path.data(),&n,nullptr)) {
                    message="[RenderDoc] capture="+std::string(path.data());
                    std::fprintf(stderr,"%s frame=%llu\n",message.c_str(),static_cast<unsigned long long>(frame));retainTwo();
                }
            }
        }else message="[RenderDoc] capture failed";
    }
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    bool down=pid==GetCurrentProcessId()&&(GetAsyncKeyState(VK_F9)&0x8000)!=0;
    if(down&&!keyDown)requested.store(true,std::memory_order_release);keyDown=down;
    if(requested.exchange(false,std::memory_order_acq_rel)) {
        if(api->IsFrameCapturing())std::fprintf(stderr,"[RenderDoc] request refused: another capture is active\n");
        else {frame=completedFrame+1;auto prefix=(output/("native_capture_"+std::to_string(GetCurrentProcessId())+"_"+std::to_string(frame))).u8string();api->SetCaptureFilePathTemplate(prefix.c_str());api->StartFrameCapture(device,nullptr);active=api->IsFrameCapturing()!=0;if(active)api->SetCaptureTitle("temp-recomp native command-stream frame");else std::fprintf(stderr,"[RenderDoc] device not hooked; initialize capture before device creation\n");}
    }
    return message;
}
