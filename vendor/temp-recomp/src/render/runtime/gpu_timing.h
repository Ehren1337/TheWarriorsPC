// Bounded asynchronous D3D11 timing. No flush, readback images or result waits.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cmath>
struct GpuTimingResult {uint64_t frame;double frameMs,drawMs;bool hasDraw;};
class GpuTiming {
    using Query=Microsoft::WRL::ComPtr<ID3D11Query>;
    struct Slot {Query disjoint,start,end,drawStart,drawEnd;bool pending=false,discard=false,hasDraw=false;uint64_t frame=0;};
    Slot slots[4];int active=-1;uint32_t ordinal=0,target=0;bool failed=false;
public:
    uint64_t completed=0,busy=0,disjoint=0,errors=0,abandoned=0;uint32_t queryObjects=0;
    void finish(ID3D11DeviceContext *context,bool discard=false) {
        if(active>=0){auto &s=slots[active];context->End(s.end.Get());context->End(s.disjoint.Get());s.pending=true;s.discard=discard;active=-1;}
    }
    template<class Emit> void boundary(ID3D11Device *device,ID3D11DeviceContext *context,bool enabled,uint64_t frame,Emit emit) {
        finish(context,!enabled);
        for(auto &s:slots) {
            if(!s.pending)continue;
            if(!enabled)s.discard=true; // Reconnection must not publish an earlier session's samples.
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};UINT64 a=0,b=0,c=0,e=0;
            HRESULT status[5]={context->GetData(s.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH),context->GetData(s.start.Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH),context->GetData(s.end.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH),S_OK,S_OK};
            if(s.hasDraw){status[3]=context->GetData(s.drawStart.Get(),&c,sizeof(c),D3D11_ASYNC_GETDATA_DONOTFLUSH);status[4]=context->GetData(s.drawEnd.Get(),&e,sizeof(e),D3D11_ASYNC_GETDATA_DONOTFLUSH);}
            bool ready=true,error=false;for(auto h:status){ready&=h==S_OK;error|=FAILED(h);}
            if(error){++errors;s.pending=false;continue;}if(!ready)continue;s.pending=false;
            if(s.discard){++abandoned;continue;}
            if(d.Disjoint||!d.Frequency){++disjoint;continue;}
            if(b<a||(s.hasDraw&&(c<a||e<c||e>b))){++errors;continue;}
            ++completed;emit(GpuTimingResult{s.frame,1000.0*double(b-a)/double(d.Frequency),s.hasDraw?1000.0*double(e-c)/double(d.Frequency):0.0,s.hasDraw});
        }
        // Periodic sampling, one frame in eight; not an unbiased distribution.
        if(!enabled||failed||frame%8)return;
        int i=0;while(i<4&&slots[i].pending)++i;if(i==4){++busy;return;}auto &s=slots[i];
        if(!s.disjoint){Query *q[]={&s.disjoint,&s.start,&s.end,&s.drawStart,&s.drawEnd};
            for(unsigned j=0;j<5;j++){D3D11_QUERY_DESC desc{j?D3D11_QUERY_TIMESTAMP:D3D11_QUERY_TIMESTAMP_DISJOINT,0};if(FAILED(device->CreateQuery(&desc,q[j]->GetAddressOf()))){++errors;failed=true;for(auto v:q){if(*v){v->Reset();--queryObjects;}}return;}++queryObjects;}}
        s.frame=frame;s.discard=false;s.hasDraw=false;ordinal=0;target=static_cast<uint32_t>((frame/8)%256);active=i;
        context->Begin(s.disjoint.Get());context->End(s.start.Get());
    }
    bool drawBegin(ID3D11DeviceContext *context) {
        if(active<0)return false;
        if(ordinal++!=target)return false;context->End(slots[active].drawStart.Get());return true;
    }
    void drawEnd(ID3D11DeviceContext *context,bool sampled) {if(sampled&&active>=0){context->End(slots[active].drawEnd.Get());slots[active].hasDraw=true;}}
    void close(ID3D11DeviceContext *context) {if(active>=0){context->End(slots[active].end.Get());context->End(slots[active].disjoint.Get());active=-1;}for(auto &s:slots){s={};}queryObjects=0;}
};
