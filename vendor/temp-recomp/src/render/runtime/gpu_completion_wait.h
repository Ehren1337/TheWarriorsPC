// Serialized native GPU completion, with CPU-visible query validation.
#pragma once
#include <d3d11_3.h>
#include <wrl/client.h>
#include <cstdint>
#include <utility>

// One outstanding private event. A failed/late request poisons the instance:
// its eventual signal can never satisfy another request. Admission is atomic.
template<class Ops> int temp_gpu_completion_protocol(Ops &ops,bool &poisoned,unsigned timeout) {
    if(!timeout || timeout>5000 || poisoned)return 0;
    if(!ops.reset() || !ops.submit() || !ops.wait(timeout) ||
       !ops.validate(timeout) || !ops.healthy()){poisoned=true;return 0;}
    return 1;
}
class TempGpuCompletionWait {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext3> context;
    Ptr<ID3D11Query> query;
    HANDLE event=nullptr;
    DWORD owner=GetCurrentThreadId();
    bool unavailable=false,poisoned=false;
    struct Ops {
        TempGpuCompletionWait &p;
        ULONGLONG began=GetTickCount64();
        bool reset(){return ResetEvent(p.event)!=FALSE;}
        bool submit(){
            if(p.device->GetDeviceRemovedReason()!=S_OK)return false;
            p.context->End(p.query.Get());
            p.context->Flush1(D3D11_CONTEXT_TYPE_ALL,p.event);return true;
        }
        bool wait(unsigned timeout){
            auto elapsed=GetTickCount64()-began;
            return elapsed<timeout && WaitForSingleObject(p.event,timeout-DWORD(elapsed))==WAIT_OBJECT_0;
        }
        bool validate(unsigned timeout){
            // Event/fence completion alone did not make nonblocking staging
            // Map ready on the tested RTX driver. Preserve the original event
            // QUERY validation, now after the OS wake rather than busy polling.
            for(;;){
                BOOL done=FALSE;
                HRESULT hr=p.context->GetData(p.query.Get(),&done,sizeof done,D3D11_ASYNC_GETDATA_DONOTFLUSH);
                ++p.queryChecks;
                if(hr==S_OK && done)return true;
                if(FAILED(hr) || GetTickCount64()-began>=timeout)return false;
                SwitchToThread();
            }
        }
        bool healthy(){return p.device->GetDeviceRemovedReason()==S_OK;}
    };
public:
    uint64_t queryChecks=0;
    ~TempGpuCompletionWait(){if(event)CloseHandle(event);}
    TempGpuCompletionWait()=default;
    TempGpuCompletionWait(const TempGpuCompletionWait&)=delete;
    TempGpuCompletionWait &operator=(const TempGpuCompletionWait&)=delete;
    // -1 unavailable BEFORE GPU submission;0 rejection/failure;1 completion.
    // Caller serializes immediate context. No image buffers or CPU pixel copies.
    int wait(ID3D11Device *d,ID3D11DeviceContext *c,unsigned timeout){
        if(!d || !c || !timeout || timeout>5000 || owner!=GetCurrentThreadId() ||
           c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return 0;
        if(poisoned)return 0;
        if(unavailable)return -1;
        Ptr<ID3D11Device> actual;c->GetDevice(actual.GetAddressOf());
        Ptr<IUnknown> a,b;
        if(FAILED(d->QueryInterface(IID_PPV_ARGS(a.GetAddressOf()))) ||
           FAILED(actual.As(&b)) || a.Get()!=b.Get())return 0;
        if(!context){
            Ptr<ID3D11DeviceContext3> nextContext;Ptr<ID3D11Query> nextQuery;
            D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};
            if(FAILED(c->QueryInterface(IID_PPV_ARGS(nextContext.GetAddressOf()))) ||
               FAILED(d->CreateQuery(&desc,nextQuery.GetAddressOf()))){
                if(d->GetDeviceRemovedReason()!=S_OK){poisoned=true;return 0;}
                unavailable=true;return -1;
            }
            HANDLE nextEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(!nextEvent){unavailable=true;return -1;}
            device=d;context=std::move(nextContext);query=std::move(nextQuery);event=nextEvent;
        }else {
            Ptr<ID3D11DeviceContext3> expected;
            if(FAILED(c->QueryInterface(IID_PPV_ARGS(expected.GetAddressOf()))) || expected.Get()!=context.Get())return 0;
        }
        Ops ops{*this};return temp_gpu_completion_protocol(ops,poisoned,timeout);
    }
};
