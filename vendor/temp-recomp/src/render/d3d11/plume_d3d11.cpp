// D3D11 extension to Plume, adapted from Urbz's existing device/resource model.
// MIT license. Format conversion adapted from Plume's MIT D3D12 backend.
#include "plume_d3d11.h"
#include "d3d11_device.h"
#include <wrl/client.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <array>
#include <cmath>
#include <limits>
#ifdef NATIVE_RECOMP_TRACY
#include <tracy/Tracy.hpp>
#define RECOMP_ZONE ZoneScoped
#define RECOMP_FRAME FrameMark
#else
#define RECOMP_ZONE ((void)0)
#define RECOMP_FRAME ((void)0)
#endif

namespace plume {
namespace {
using Microsoft::WRL::ComPtr;
[[noreturn]] void unsupported(const char *what) { throw std::invalid_argument(std::string("Plume D3D11: ") + what); }
void require(bool yes, const char *what) { if (!yes) unsupported(what); }
void checked(HRESULT hr, const char *what) { if (FAILED(hr)) throw std::runtime_error(std::string("Plume D3D11: ") + what + " (HRESULT " + std::to_string(static_cast<unsigned>(hr)) + ")"); }
UINT narrow(uint64_t value) { require(value <= UINT_MAX, "size exceeds D3D11's 32-bit resource limit"); return static_cast<UINT>(value); }
void nameObject(ID3D11DeviceChild *p, const std::string &name) { if(p) checked(p->SetPrivateData(WKPDID_D3DDebugObjectName, narrow(name.size()), name.data()), "set object name"); }
    static DXGI_FORMAT toDXGI(RenderFormat format) {
        switch (format) {
        case RenderFormat::UNKNOWN:
            return DXGI_FORMAT_UNKNOWN;
        case RenderFormat::R32G32B32A32_TYPELESS:
            return DXGI_FORMAT_R32G32B32A32_TYPELESS;
        case RenderFormat::R32G32B32A32_FLOAT:
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case RenderFormat::R32G32B32A32_UINT:
            return DXGI_FORMAT_R32G32B32A32_UINT;
        case RenderFormat::R32G32B32A32_SINT:
            return DXGI_FORMAT_R32G32B32A32_SINT;
        case RenderFormat::R32G32B32_TYPELESS:
            return DXGI_FORMAT_R32G32B32_TYPELESS;
        case RenderFormat::R32G32B32_FLOAT:
            return DXGI_FORMAT_R32G32B32_FLOAT;
        case RenderFormat::R32G32B32_UINT:
            return DXGI_FORMAT_R32G32B32_UINT;
        case RenderFormat::R32G32B32_SINT:
            return DXGI_FORMAT_R32G32B32_SINT;
        case RenderFormat::R16G16B16A16_TYPELESS:
            return DXGI_FORMAT_R16G16B16A16_TYPELESS;
        case RenderFormat::R16G16B16A16_FLOAT:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case RenderFormat::R16G16B16A16_UNORM:
            return DXGI_FORMAT_R16G16B16A16_UNORM;
        case RenderFormat::R16G16B16A16_UINT:
            return DXGI_FORMAT_R16G16B16A16_UINT;
        case RenderFormat::R16G16B16A16_SNORM:
            return DXGI_FORMAT_R16G16B16A16_SNORM;
        case RenderFormat::R16G16B16A16_SINT:
            return DXGI_FORMAT_R16G16B16A16_SINT;
        case RenderFormat::R32G32_TYPELESS:
            return DXGI_FORMAT_R32G32_TYPELESS;
        case RenderFormat::R32G32_FLOAT:
            return DXGI_FORMAT_R32G32_FLOAT;
        case RenderFormat::R32G32_UINT:
            return DXGI_FORMAT_R32G32_UINT;
        case RenderFormat::R32G32_SINT:
            return DXGI_FORMAT_R32G32_SINT;
        case RenderFormat::R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_TYPELESS;
        case RenderFormat::R8G8B8A8_UNORM:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case RenderFormat::R8G8B8A8_UINT:
            return DXGI_FORMAT_R8G8B8A8_UINT;
        case RenderFormat::R8G8B8A8_SNORM:
            return DXGI_FORMAT_R8G8B8A8_SNORM;
        case RenderFormat::R8G8B8A8_SINT:
            return DXGI_FORMAT_R8G8B8A8_SINT;
        case RenderFormat::B8G8R8A8_UNORM:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case RenderFormat::R16G16_TYPELESS:
            return DXGI_FORMAT_R16G16_TYPELESS;
        case RenderFormat::R16G16_FLOAT:
            return DXGI_FORMAT_R16G16_FLOAT;
        case RenderFormat::R16G16_UNORM:
            return DXGI_FORMAT_R16G16_UNORM;
        case RenderFormat::R16G16_UINT:
            return DXGI_FORMAT_R16G16_UINT;
        case RenderFormat::R16G16_SNORM:
            return DXGI_FORMAT_R16G16_SNORM;
        case RenderFormat::R16G16_SINT:
            return DXGI_FORMAT_R16G16_SINT;
        case RenderFormat::R32_TYPELESS:
            return DXGI_FORMAT_R32_TYPELESS;
        case RenderFormat::D32_FLOAT:
            return DXGI_FORMAT_D32_FLOAT;
        case RenderFormat::D32_FLOAT_S8_UINT:
            // In order to be able to create both depth-stencil and shader resource views,
            // we must use R32G8X24_TYPELESS as the base type and specialize later.
            return DXGI_FORMAT_R32G8X24_TYPELESS;
        case RenderFormat::R32_FLOAT:
            return DXGI_FORMAT_R32_FLOAT;
        case RenderFormat::R32_UINT:
            return DXGI_FORMAT_R32_UINT;
        case RenderFormat::R32_SINT:
            return DXGI_FORMAT_R32_SINT;
        case RenderFormat::R8G8_TYPELESS:
            return DXGI_FORMAT_R8G8_TYPELESS;
        case RenderFormat::R8G8_UNORM:
            return DXGI_FORMAT_R8G8_UNORM;
        case RenderFormat::R8G8_UINT:
            return DXGI_FORMAT_R8G8_UINT;
        case RenderFormat::R8G8_SNORM:
            return DXGI_FORMAT_R8G8_SNORM;
        case RenderFormat::R8G8_SINT:
            return DXGI_FORMAT_R8G8_SINT;
        case RenderFormat::R16_TYPELESS:
            return DXGI_FORMAT_R16_TYPELESS;
        case RenderFormat::R16_FLOAT:
            return DXGI_FORMAT_R16_FLOAT;
        case RenderFormat::D16_UNORM:
            return DXGI_FORMAT_D16_UNORM;
        case RenderFormat::R16_UNORM:
            return DXGI_FORMAT_R16_UNORM;
        case RenderFormat::R16_UINT:
            return DXGI_FORMAT_R16_UINT;
        case RenderFormat::R16_SNORM:
            return DXGI_FORMAT_R16_SNORM;
        case RenderFormat::R16_SINT:
            return DXGI_FORMAT_R16_SINT;
        case RenderFormat::R8_TYPELESS:
            return DXGI_FORMAT_R8_TYPELESS;
        case RenderFormat::R8_UNORM:
            return DXGI_FORMAT_R8_UNORM;
        case RenderFormat::R8_UINT:
            return DXGI_FORMAT_R8_UINT;
        case RenderFormat::R8_SNORM:
            return DXGI_FORMAT_R8_SNORM;
        case RenderFormat::R8_SINT:
            return DXGI_FORMAT_R8_SINT;
        case RenderFormat::BC1_TYPELESS:
            return DXGI_FORMAT_BC1_TYPELESS;
        case RenderFormat::BC1_UNORM:
            return DXGI_FORMAT_BC1_UNORM;
        case RenderFormat::BC1_UNORM_SRGB:
            return DXGI_FORMAT_BC1_UNORM_SRGB;
        case RenderFormat::BC2_TYPELESS:
            return DXGI_FORMAT_BC2_TYPELESS;
        case RenderFormat::BC2_UNORM:
            return DXGI_FORMAT_BC2_UNORM;
        case RenderFormat::BC2_UNORM_SRGB:
            return DXGI_FORMAT_BC2_UNORM_SRGB;
        case RenderFormat::BC3_TYPELESS:
            return DXGI_FORMAT_BC3_TYPELESS;
        case RenderFormat::BC3_UNORM:
            return DXGI_FORMAT_BC3_UNORM;
        case RenderFormat::BC3_UNORM_SRGB:
            return DXGI_FORMAT_BC3_UNORM_SRGB;
        case RenderFormat::BC4_TYPELESS:
            return DXGI_FORMAT_BC4_TYPELESS;
        case RenderFormat::BC4_UNORM:
            return DXGI_FORMAT_BC4_UNORM;
        case RenderFormat::BC4_SNORM:
            return DXGI_FORMAT_BC4_SNORM;
        case RenderFormat::BC5_TYPELESS:
            return DXGI_FORMAT_BC5_TYPELESS;
        case RenderFormat::BC5_UNORM:
            return DXGI_FORMAT_BC5_UNORM;
        case RenderFormat::BC5_SNORM:
            return DXGI_FORMAT_BC5_SNORM;
        case RenderFormat::BC6H_TYPELESS:
            return DXGI_FORMAT_BC6H_TYPELESS;
        case RenderFormat::BC6H_UF16:
            return DXGI_FORMAT_BC6H_UF16;
        case RenderFormat::BC6H_SF16:
            return DXGI_FORMAT_BC6H_SF16;
        case RenderFormat::BC7_TYPELESS:
            return DXGI_FORMAT_BC7_TYPELESS;
        case RenderFormat::BC7_UNORM:
            return DXGI_FORMAT_BC7_UNORM;
        case RenderFormat::BC7_UNORM_SRGB:
            return DXGI_FORMAT_BC7_UNORM_SRGB;
        default:
            assert(false && "Unknown format.");
            return DXGI_FORMAT_FORCE_UINT;
        }
    }

struct State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool borrowed = false;
};
using StatePtr = std::shared_ptr<State>;
template<class T, class B> const T &as(const B *b) {
    auto p = dynamic_cast<const T *>(b); require(p != nullptr, "object is null or belongs to a different backend"); return *p;
}
void owner(const StatePtr &a, const StatePtr &b) { require(a->device.Get() == b->device.Get(), "objects belong to different devices"); }
void resourceOwner(const StatePtr &s, ID3D11Resource *r) {
    require(r != nullptr, "null native resource"); ComPtr<ID3D11Device> d; r->GetDevice(&d); require(d.Get() == s->device.Get(), "native resource belongs to another device");
}
struct BufferView : RenderBufferFormattedView { RenderFormat format; explicit BufferView(RenderFormat f):format(f) {} };
struct Buffer : RenderBuffer {
    StatePtr state; ComPtr<ID3D11Buffer> native; D3D11_BUFFER_DESC desc{}; bool mapped = false;
    Buffer(StatePtr s, ID3D11Buffer *b): state(std::move(s)), native(b) { resourceOwner(state,b); b->GetDesc(&desc); }
    ~Buffer() override { if(mapped) state->context->Unmap(native.Get(),0); }
    void *map(uint32_t subresource, const RenderRange *range) override {
        RECOMP_ZONE;
        require(subresource == 0 && !mapped, "invalid or already mapped buffer");
        if(range) require(range->begin <= range->end && range->end <= desc.ByteWidth, "buffer map range out of bounds");
        D3D11_MAP mode;
        if(desc.Usage == D3D11_USAGE_STAGING && (desc.CPUAccessFlags & D3D11_CPU_ACCESS_READ)) mode=D3D11_MAP_READ;
        else { require(desc.Usage == D3D11_USAGE_DYNAMIC && (desc.CPUAccessFlags & D3D11_CPU_ACCESS_WRITE), "only upload/readback buffers are mappable"); mode=D3D11_MAP_WRITE_DISCARD; }
        D3D11_MAPPED_SUBRESOURCE m{}; checked(state->context->Map(native.Get(),0,mode,0,&m),"map buffer"); mapped=true; return m.pData;
    }
    void unmap(uint32_t subresource, const RenderRange *range) override {
        require(subresource==0 && mapped,"buffer was not mapped");
        if(range) require(range->begin<=range->end && range->end<=desc.ByteWidth,"buffer write range out of bounds");
        state->context->Unmap(native.Get(),0); mapped=false;
    }
    std::unique_ptr<RenderBufferFormattedView> createBufferFormattedView(RenderFormat f) override {
        require(f!=RenderFormat::UNKNOWN && RenderFormatSize(f)>0,"unknown buffer view format"); return std::make_unique<BufferView>(f);
    }
    void setName(const std::string &name) override { nameObject(native.Get(),name); }
    uint64_t getDeviceAddress() const override { unsupported("GPU buffer addresses are unavailable"); }
};
struct TextureView : RenderTextureView { RenderTextureViewDesc desc; explicit TextureView(const RenderTextureViewDesc &d):desc(d) {} };
struct Texture : RenderTexture {
    StatePtr state; ComPtr<ID3D11Texture2D> native; D3D11_TEXTURE2D_DESC desc{}; RenderFormat format;
    Texture(StatePtr s, ID3D11Texture2D *t, RenderFormat f): state(std::move(s)),native(t),format(f) { resourceOwner(state,t); t->GetDesc(&desc); }
    std::unique_ptr<RenderTextureView> createTextureView(const RenderTextureViewDesc &d) const override {
        require(d.dimension==RenderTextureViewDimension::TEXTURE_2D || d.dimension==RenderTextureViewDimension::TEXTURE_CUBE,"only 2D/array/cube views are supported");
        require(d.mipSlice<desc.MipLevels && d.arrayIndex<desc.ArraySize,"texture view range out of bounds");
        require(d.mipLevels==UINT32_MAX || (d.mipLevels>0 && d.mipLevels<=desc.MipLevels-d.mipSlice),"texture view mip count out of bounds");
        require(d.arraySize==UINT32_MAX || (d.arraySize>0 && d.arraySize<=desc.ArraySize-d.arrayIndex),"texture view array size out of bounds");
        require(d.componentMapping.r==RenderSwizzle::IDENTITY && d.componentMapping.g==RenderSwizzle::IDENTITY && d.componentMapping.b==RenderSwizzle::IDENTITY && d.componentMapping.a==RenderSwizzle::IDENTITY,"component swizzles require shader adaptation");
        return std::make_unique<TextureView>(d);
    }
    void setName(const std::string &name) override { nameObject(native.Get(),name); }
};
struct Shader : RenderShader {
    std::vector<uint8_t> bytes;
    Shader(const void *data, uint64_t size, RenderShaderFormat format) {
        require(format==RenderShaderFormat::DXBC,"D3D11 requires DXBC shader model 5 bytecode");
        require(data && size>=4 && size<=16*1024*1024 && std::memcmp(data,"DXBC",4)==0,"invalid DXBC data");
        auto p=static_cast<const uint8_t *>(data); bytes.assign(p,p+size);
    }
    void setName(const std::string &) override { }
};
struct Sampler : RenderSampler { StatePtr state; ComPtr<ID3D11SamplerState> native; };
struct Layout : RenderPipelineLayout {
    StatePtr state; std::vector<RenderPushConstantRange> push; std::vector<std::vector<RenderDescriptorRange>> sets;
    explicit Layout(StatePtr s,const RenderPipelineLayoutDesc &d):state(std::move(s)) {
        require(!d.isLocal && !d.rootDescriptorDescsCount,"local/raytracing and root descriptors are unavailable");
        require(d.pushConstantRangesCount<=14 && (!d.pushConstantRangesCount || d.pushConstantRanges),"invalid push constant ranges");
        for(uint32_t i=0;i<d.pushConstantRangesCount;i++) {
            auto r=d.pushConstantRanges[i]; require(r.binding<14 && r.offset%4==0 && r.size>0 && r.size%4==0 && uint64_t(r.offset)+r.size<=65536,"invalid push constant range");
            require(r.stageFlags && !(r.stageFlags & ~(RenderShaderStageFlag::VERTEX|RenderShaderStageFlag::GEOMETRY|RenderShaderStageFlag::PIXEL|RenderShaderStageFlag::COMPUTE)),"unsupported push constant stages"); push.push_back(r);
        }
        require(d.descriptorSetDescsCount<=16 && (!d.descriptorSetDescsCount || d.descriptorSetDescs),"invalid descriptor layout");
        for(uint32_t i=0;i<d.descriptorSetDescsCount;i++) {
            auto &set=d.descriptorSetDescs[i]; require(!set.lastRangeIsBoundless && (!set.descriptorRangesCount || set.descriptorRanges),"bindless or invalid descriptor sets are unavailable");
            std::vector<RenderDescriptorRange> ranges;
            for(uint32_t j=0;j<set.descriptorRangesCount;j++) { auto r=set.descriptorRanges[j]; r.immutableSampler=nullptr; ranges.push_back(r); }
            sets.push_back(std::move(ranges));
        }
    }
};
struct Binding {
    RenderDescriptorRangeType type; uint32_t slot;
    ComPtr<ID3D11Buffer> buffer; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11UnorderedAccessView> uav; ComPtr<ID3D11SamplerState> sampler;
};
struct DescriptorSet : RenderDescriptorSet {
    StatePtr state; std::vector<Binding> bindings;
    DescriptorSet(StatePtr s,const RenderDescriptorSetDesc &d):state(std::move(s)) {
        require(!d.lastRangeIsBoundless && (!d.descriptorRangesCount || d.descriptorRanges),"invalid/bindless descriptors");
        for(uint32_t i=0;i<d.descriptorRangesCount;i++) {
            auto &r=d.descriptorRanges[i]; uint32_t max=128;
            switch(r.type) {
                case RenderDescriptorRangeType::CONSTANT_BUFFER:max=14;break;
                case RenderDescriptorRangeType::SAMPLER:max=16;break;
                case RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER:case RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER:
                case RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER:case RenderDescriptorRangeType::READ_WRITE_TEXTURE:max=8;break;
                case RenderDescriptorRangeType::TEXTURE:case RenderDescriptorRangeType::FORMATTED_BUFFER:
                case RenderDescriptorRangeType::STRUCTURED_BUFFER:case RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER:break;
                default:unsupported("unsupported descriptor type");
            }
            require(r.count>0 && uint64_t(r.binding)+r.count<=max,"descriptor binding exceeds D3D11 limit");
            for(uint32_t j=0;j<r.count;j++) {
                for(auto &b:bindings) require(!(b.type==r.type && b.slot==r.binding+j),"overlapping descriptor bindings");
                Binding b{};b.type=r.type;b.slot=r.binding+j;bindings.push_back(std::move(b));
                if(r.immutableSampler) setSampler(static_cast<uint32_t>(bindings.size()-1),r.immutableSampler[j]);
            }
        }
    }
    void setBuffer(uint32_t i,const RenderBuffer *base,uint64_t size,const RenderBufferStructuredView *structured,const RenderBufferFormattedView *formatted) override {
        require(i<bindings.size(),"descriptor index out of bounds");auto &dst=bindings[i];
        if(!base) { dst.buffer.Reset();dst.srv.Reset();dst.uav.Reset();return; }
        auto &b=as<Buffer>(base); owner(state,b.state); require(!b.mapped,"mapped buffer cannot be bound");
        if(size==0)size=b.desc.ByteWidth;require(size<=b.desc.ByteWidth,"buffer view size out of bounds");
        if(dst.type==RenderDescriptorRangeType::CONSTANT_BUFFER) {
            require((b.desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER) && size==b.desc.ByteWidth,"constant buffers bind whole allocations");dst.buffer=b.native;return;
        }
        bool writable=dst.type==RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER || dst.type==RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER || dst.type==RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER;
        bool raw=dst.type==RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER || dst.type==RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER;
        bool str=dst.type==RenderDescriptorRangeType::STRUCTURED_BUFFER || dst.type==RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER;
        bool fmt=dst.type==RenderDescriptorRangeType::FORMATTED_BUFFER || dst.type==RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER;
        require(raw||str||fmt,"descriptor is not a buffer view");
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;uint32_t stride=4,first=0;
        if(str) { require(structured && structured->structureByteStride==b.desc.StructureByteStride && b.desc.StructureByteStride,"structured buffer stride differs from resource");stride=structured->structureByteStride;first=structured->firstElement; }
        if(fmt) { auto &v=as<BufferView>(formatted);format=toDXGI(v.format);stride=RenderFormatSize(v.format);require(stride>0,"invalid formatted buffer stride"); }
        if(raw) { require(b.desc.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS,"raw buffer flag missing");format=DXGI_FORMAT_R32_TYPELESS; }
        require(size%stride==0 && uint64_t(first)*stride+size<=b.desc.ByteWidth,"buffer view range invalid");
        if(writable) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=format;v.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;v.Buffer.FirstElement=first;v.Buffer.NumElements=narrow(size/stride);v.Buffer.Flags=raw?D3D11_BUFFER_UAV_FLAG_RAW:0;
            checked(state->device->CreateUnorderedAccessView(b.native.Get(),&v,&dst.uav),"create buffer UAV");dst.srv.Reset();
        } else {
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=format;v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;v.BufferEx.FirstElement=first;v.BufferEx.NumElements=narrow(size/stride);v.BufferEx.Flags=raw?D3D11_BUFFEREX_SRV_FLAG_RAW:0;
            checked(state->device->CreateShaderResourceView(b.native.Get(),&v,&dst.srv),"create buffer SRV");dst.uav.Reset();
        }
    }
    void setTexture(uint32_t i,const RenderTexture *base,RenderTextureLayout,const RenderTextureView *view) override {
        require(i<bindings.size(),"texture descriptor index out of bounds");auto &dst=bindings[i];
        require(dst.type==RenderDescriptorRangeType::TEXTURE || dst.type==RenderDescriptorRangeType::READ_WRITE_TEXTURE,"descriptor is not a texture");
        if(!base) { dst.srv.Reset();dst.uav.Reset();return; }
        auto &t=as<Texture>(base);owner(state,t.state);
        RenderTextureViewDesc d=RenderTextureViewDesc::Texture2D(t.format);if(view)d=as<TextureView>(view).desc;
        auto validated=t.createTextureView(d);(void)validated;
        UINT mips=d.mipLevels==UINT32_MAX?t.desc.MipLevels-d.mipSlice:d.mipLevels;
        UINT count=d.arraySize==UINT32_MAX?t.desc.ArraySize-d.arrayIndex:d.arraySize;
        DXGI_FORMAT format=toDXGI(d.format);
        if(dst.type==RenderDescriptorRangeType::READ_WRITE_TEXTURE) {
            require(t.desc.SampleDesc.Count==1 && d.dimension!=RenderTextureViewDimension::TEXTURE_CUBE,"MSAA/cube UAV unsupported");
            D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=format;
            if(t.desc.ArraySize>1) { v.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2DARRAY;v.Texture2DArray={d.mipSlice,d.arrayIndex,count}; }
            else { v.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;v.Texture2D.MipSlice=d.mipSlice; }
            checked(state->device->CreateUnorderedAccessView(t.native.Get(),&v,&dst.uav),"create texture UAV");
        } else {
            if(format==DXGI_FORMAT_D32_FLOAT)format=DXGI_FORMAT_R32_FLOAT;
            if(format==DXGI_FORMAT_D16_UNORM)format=DXGI_FORMAT_R16_UNORM;
            if(format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)format=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=format;
            if(d.dimension==RenderTextureViewDimension::TEXTURE_CUBE) {
                require(t.desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE,"cube resource flag missing");require(count%6==0,"cube faces incomplete");
                v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;v.TextureCubeArray={d.mipSlice,mips,d.arrayIndex,count/6};
            } else if(t.desc.SampleDesc.Count>1) {
                if(t.desc.ArraySize>1){v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;v.Texture2DMSArray={d.arrayIndex,count};}else v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMS;
            } else if(t.desc.ArraySize>1) { v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;v.Texture2DArray={d.mipSlice,mips,d.arrayIndex,count}; }
            else {v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D={d.mipSlice,mips};}
            checked(state->device->CreateShaderResourceView(t.native.Get(),&v,&dst.srv),"create texture SRV");
        }
    }
    void setSampler(uint32_t i,const RenderSampler *base) override {
        require(i<bindings.size() && bindings[i].type==RenderDescriptorRangeType::SAMPLER,"invalid sampler descriptor");
        if(!base) { bindings[i].sampler.Reset();return; }auto &s=as<Sampler>(base);owner(state,s.state);bindings[i].sampler=s.native;
    }
    void setAccelerationStructure(uint32_t,const RenderAccelerationStructure *) override { unsupported("raytracing is unavailable"); }
};
struct Pipeline : RenderPipeline {
    StatePtr state; ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11InputLayout> input;ComPtr<ID3D11BlendState> blend;ComPtr<ID3D11DepthStencilState> depth;ComPtr<ID3D11RasterizerState> raster;
    D3D11_PRIMITIVE_TOPOLOGY topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;uint32_t stencilRef=0;
    void setName(const std::string &n) override { nameObject(vs.Get(),n);nameObject(gs.Get(),n);nameObject(ps.Get(),n);nameObject(cs.Get(),n); }
    RenderPipelineProgram getProgram(const std::string &) const override { unsupported("raytracing programs are unavailable"); }
};
struct Framebuffer : RenderFramebuffer {
    StatePtr state;std::vector<ComPtr<ID3D11RenderTargetView>> colors;ComPtr<ID3D11DepthStencilView> depth;uint32_t width=0,height=0;
    Framebuffer(StatePtr s,const RenderFramebufferDesc &d):state(std::move(s)) {
        require(d.colorAttachmentsCount<=8 && (d.colorAttachmentsCount || d.depthAttachment),"invalid framebuffer attachments");
        auto dimensions=[&](const Texture &t,const RenderTextureViewDesc &v) {
            auto valid=t.createTextureView(v);(void)valid;
            uint32_t w=std::max(1u,t.desc.Width>>v.mipSlice),h=std::max(1u,t.desc.Height>>v.mipSlice);
            if(!width){width=w;height=h;}else require(width==w && height==h,"framebuffer attachment sizes differ");
        };
        for(uint32_t i=0;i<d.colorAttachmentsCount;i++) {
            require(d.colorAttachments,"null color attachments");auto &t=as<Texture>(d.colorAttachments[i]);owner(state,t.state);
            auto v=RenderTextureViewDesc::Texture2D(t.format);if(d.colorAttachmentViews && d.colorAttachmentViews[i])v=as<TextureView>(d.colorAttachmentViews[i]).desc;dimensions(t,v);
            D3D11_RENDER_TARGET_VIEW_DESC r{};r.Format=toDXGI(v.format);UINT count=v.arraySize==UINT32_MAX?t.desc.ArraySize-v.arrayIndex:v.arraySize;
            if(t.desc.SampleDesc.Count>1) { if(t.desc.ArraySize>1){r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;r.Texture2DMSArray={v.arrayIndex,count};}else r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DMS; }
            else if(t.desc.ArraySize>1){r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;r.Texture2DArray={v.mipSlice,v.arrayIndex,count};}
            else {r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;r.Texture2D.MipSlice=v.mipSlice;}
            ComPtr<ID3D11RenderTargetView> rtv;checked(state->device->CreateRenderTargetView(t.native.Get(),&r,&rtv),"create framebuffer RTV");colors.push_back(std::move(rtv));
        }
        if(d.depthAttachment) {
            auto &t=as<Texture>(d.depthAttachment);owner(state,t.state);auto v=RenderTextureViewDesc::Texture2D(t.format);if(d.depthAttachmentView)v=as<TextureView>(d.depthAttachmentView).desc;dimensions(t,v);
            D3D11_DEPTH_STENCIL_VIEW_DESC z{};z.Format=toDXGI(v.format);UINT count=v.arraySize==UINT32_MAX?t.desc.ArraySize-v.arrayIndex:v.arraySize;
            if(d.depthAttachmentReadOnly) {z.Flags=D3D11_DSV_READ_ONLY_DEPTH;if(RenderFormatIsStencil(v.format))z.Flags|=D3D11_DSV_READ_ONLY_STENCIL;}
            if(t.desc.SampleDesc.Count>1){if(t.desc.ArraySize>1){z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;z.Texture2DMSArray={v.arrayIndex,count};}else z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DMS;}
            else if(t.desc.ArraySize>1){z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;z.Texture2DArray={v.mipSlice,v.arrayIndex,count};}
            else {z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;z.Texture2D.MipSlice=v.mipSlice;}
            checked(state->device->CreateDepthStencilView(t.native.Get(),&z,&depth),"create framebuffer DSV");
        }
    }
    uint32_t getWidth() const override{return width;}uint32_t getHeight() const override{return height;}
};
struct Fence : RenderCommandFence { StatePtr state;ComPtr<ID3D11Query> query;bool submitted=false; explicit Fence(StatePtr s):state(std::move(s)){D3D11_QUERY_DESC d{D3D11_QUERY_EVENT,0};checked(state->device->CreateQuery(&d,&query),"create event fence");} };
struct Semaphore : RenderCommandSemaphore { StatePtr state;bool signaled=false;explicit Semaphore(StatePtr s):state(std::move(s)){} };
void waitFence(Fence &f) {
    RECOMP_ZONE;
    require(f.submitted,"fence has never been submitted");f.state->context->Flush();auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(;;) { BOOL complete=FALSE;auto hr=f.state->context->GetData(f.query.Get(),&complete,sizeof(complete),D3D11_ASYNC_GETDATA_DONOTFLUSH);checked(hr,"wait fence");if(hr==S_OK && complete)return;
        checked(f.state->device->GetDeviceRemovedReason(),"device removed while waiting");if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("Plume D3D11: fence wait timed out");std::this_thread::yield(); }
}

struct CommandList : RenderCommandList {
    StatePtr state;ComPtr<ID3D11DeviceContext> context;ComPtr<ID3D11CommandList> native;bool recording=false,immediate=false;
    const Layout *graphicsLayout=nullptr,*computeLayout=nullptr;
    std::vector<ComPtr<ID3D11RenderTargetView>> colors;ComPtr<ID3D11DepthStencilView> depth;
    struct Push {ComPtr<ID3D11Buffer> buffer;std::vector<uint8_t> bytes;};
    std::array<Push,14> graphicsPush,computePush;
    explicit CommandList(StatePtr s,bool direct=false):state(std::move(s)),immediate(direct){if(immediate)context=state->context;else checked(state->device->CreateDeferredContext(0,&context),"create deferred command context");}
    void active() const { require(recording,"command list is not recording"); }
    void begin() override {require(!recording,"command list already recording");if(!immediate)context->ClearState();native.Reset();colors.clear();depth.Reset();graphicsLayout=computeLayout=nullptr;recording=true;}
    void end() override {active();if(!immediate)checked(context->FinishCommandList(FALSE,&native),"finish command list");recording=false;graphicsLayout=computeLayout=nullptr;}
    void barriers(RenderBarrierStages,const RenderBufferBarrier *bs,uint32_t bn,const RenderTextureBarrier *ts,uint32_t tn) override {
        active();require((!bn||bs)&&(!tn||ts),"null barrier arrays");bool unbindOutput=false;
        for(uint32_t i=0;i<bn;i++)owner(state,as<Buffer>(bs[i].buffer).state);
        for(uint32_t i=0;i<tn;i++){owner(state,as<Texture>(ts[i].texture).state);if(ts[i].layout!=RenderTextureLayout::COLOR_WRITE && ts[i].layout!=RenderTextureLayout::DEPTH_WRITE)unbindOutput=true;}
        if(!bn && !tn)return;
        ID3D11ShaderResourceView *srvs[128]{};context->VSSetShaderResources(0,128,srvs);context->GSSetShaderResources(0,128,srvs);context->PSSetShaderResources(0,128,srvs);context->CSSetShaderResources(0,128,srvs);
        ID3D11UnorderedAccessView *uavs[8]{};context->CSSetUnorderedAccessViews(0,8,uavs,nullptr);
        context->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,nullptr,nullptr,0,8,uavs,nullptr);
        if(unbindOutput)context->OMSetRenderTargets(0,nullptr,nullptr);
        // D3D11 orders hazards implicitly. Unbinding incompatible roles avoids
        // debug-layer hazard warnings; it does not flush or wait for the GPU.
    }
    void dispatch(uint32_t x,uint32_t y,uint32_t z) override{active();require(x<=65535 && y<=65535 && z<=65535,"dispatch limits exceeded");context->Dispatch(x,y,z);}
    void traceRays(uint32_t,uint32_t,uint32_t,RenderBufferReference,const RenderShaderBindingGroupsInfo &) override{unsupported("raytracing is unavailable");}
    void drawInstanced(uint32_t n,uint32_t instances,uint32_t first,uint32_t baseInstance) override{active();context->DrawInstanced(n,instances,first,baseInstance);}
    void drawIndexedInstanced(uint32_t n,uint32_t instances,uint32_t first,int32_t baseVertex,uint32_t baseInstance) override{active();context->DrawIndexedInstanced(n,instances,first,baseVertex,baseInstance);}
    void setPipeline(const RenderPipeline *base) override {
        active();auto &p=as<Pipeline>(base);owner(state,p.state);
        if(p.cs){context->CSSetShader(p.cs.Get(),nullptr,0);return;}
        context->VSSetShader(p.vs.Get(),nullptr,0);context->GSSetShader(p.gs.Get(),nullptr,0);context->PSSetShader(p.ps.Get(),nullptr,0);
        context->IASetInputLayout(p.input.Get());context->IASetPrimitiveTopology(p.topology);context->RSSetState(p.raster.Get());
        const float blend[4]{1,1,1,1};context->OMSetBlendState(p.blend.Get(),blend,UINT_MAX);context->OMSetDepthStencilState(p.depth.Get(),p.stencilRef);
    }
    void setComputePipelineLayout(const RenderPipelineLayout *p) override{active();auto &l=as<Layout>(p);owner(state,l.state);computeLayout=&l;}
    void setGraphicsPipelineLayout(const RenderPipelineLayout *p) override{active();auto &l=as<Layout>(p);owner(state,l.state);graphicsLayout=&l;}
    void push(bool compute,uint32_t index,const void *data,uint32_t offset,uint32_t size) {
        active();auto l=compute?computeLayout:graphicsLayout;require(l && index<l->push.size(),"push range missing");auto &r=l->push[index];
        if(!size)size=r.size-offset;require(data && offset<=r.size && size<=r.size-offset && size%4==0 && offset%4==0,"push update range invalid");
        auto &p=(compute?computePush:graphicsPush)[index];uint32_t extent=(r.offset+r.size+15)&~15u;
        if(p.bytes.size()!=extent){p.bytes.assign(extent,0);p.buffer.Reset();D3D11_BUFFER_DESC d{};d.ByteWidth=extent;d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;checked(state->device->CreateBuffer(&d,nullptr,&p.buffer),"create push constant buffer");}
        std::memcpy(p.bytes.data()+r.offset+offset,data,size);D3D11_MAPPED_SUBRESOURCE m{};checked(context->Map(p.buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"upload push constants");std::memcpy(m.pData,p.bytes.data(),extent);context->Unmap(p.buffer.Get(),0);
        auto b=p.buffer.Get();if(compute){require(r.stageFlags&RenderShaderStageFlag::COMPUTE,"push range is not compute-visible");context->CSSetConstantBuffers(r.binding,1,&b);}
        else {if(r.stageFlags&RenderShaderStageFlag::VERTEX)context->VSSetConstantBuffers(r.binding,1,&b);if(r.stageFlags&RenderShaderStageFlag::GEOMETRY)context->GSSetConstantBuffers(r.binding,1,&b);if(r.stageFlags&RenderShaderStageFlag::PIXEL)context->PSSetConstantBuffers(r.binding,1,&b);}
    }
    void setComputePushConstants(uint32_t i,const void *p,uint32_t o,uint32_t n) override{push(true,i,p,o,n);}
    void setGraphicsPushConstants(uint32_t i,const void *p,uint32_t o,uint32_t n) override{push(false,i,p,o,n);}
    void descriptors(bool compute,RenderDescriptorSet *base,uint32_t index) {
        active();auto &d=as<DescriptorSet>(base);owner(state,d.state);auto l=compute?computeLayout:graphicsLayout;require(l && index<l->sets.size(),"descriptor layout missing");
        size_t j=0;for(auto &r:l->sets[index])for(uint32_t k=0;k<r.count;k++,j++)require(j<d.bindings.size() && d.bindings[j].type==r.type && d.bindings[j].slot==r.binding+k,"descriptor set layout mismatch");require(j==d.bindings.size(),"descriptor set size mismatch");
        for(auto &b:d.bindings) {
            if(b.type==RenderDescriptorRangeType::CONSTANT_BUFFER){auto p=b.buffer.Get();if(compute)context->CSSetConstantBuffers(b.slot,1,&p);else{context->VSSetConstantBuffers(b.slot,1,&p);context->GSSetConstantBuffers(b.slot,1,&p);context->PSSetConstantBuffers(b.slot,1,&p);}}
            else if(b.type==RenderDescriptorRangeType::SAMPLER){auto p=b.sampler.Get();if(compute)context->CSSetSamplers(b.slot,1,&p);else{context->VSSetSamplers(b.slot,1,&p);context->GSSetSamplers(b.slot,1,&p);context->PSSetSamplers(b.slot,1,&p);}}
            else if(b.type==RenderDescriptorRangeType::READ_WRITE_TEXTURE || b.type==RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER || b.type==RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER || b.type==RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER){auto p=b.uav.Get();if(compute)context->CSSetUnorderedAccessViews(b.slot,1,&p,nullptr);else{require(b.slot>=colors.size(),"pixel UAV overlaps framebuffer slots");context->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,nullptr,nullptr,b.slot,1,&p,nullptr);}}
            else{auto p=b.srv.Get();if(compute)context->CSSetShaderResources(b.slot,1,&p);else{context->VSSetShaderResources(b.slot,1,&p);context->GSSetShaderResources(b.slot,1,&p);context->PSSetShaderResources(b.slot,1,&p);}}
        }
    }
    void setComputeDescriptorSet(RenderDescriptorSet *d,uint32_t i) override{descriptors(true,d,i);}
    void setGraphicsDescriptorSet(RenderDescriptorSet *d,uint32_t i) override{descriptors(false,d,i);}
    void setGraphicsRootDescriptor(RenderBufferReference,uint32_t) override{unsupported("root descriptors are unavailable");}
    void setRaytracingPipelineLayout(const RenderPipelineLayout *) override{unsupported("raytracing is unavailable");}
    void setRaytracingPushConstants(uint32_t,const void *,uint32_t,uint32_t) override{unsupported("raytracing is unavailable");}
    void setRaytracingDescriptorSet(RenderDescriptorSet *,uint32_t) override{unsupported("raytracing is unavailable");}
    void setIndexBuffer(const RenderIndexBufferView *v) override {
        active();if(!v){context->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);return;}auto &b=as<Buffer>(v->buffer.ref);owner(state,b.state);
        require(v->format==RenderFormat::R16_UINT || v->format==RenderFormat::R32_UINT,"index format must be R16/R32");require(v->buffer.offset<=b.desc.ByteWidth && v->size<=b.desc.ByteWidth-v->buffer.offset && v->buffer.offset%RenderFormatSize(v->format)==0,"index range invalid");context->IASetIndexBuffer(b.native.Get(),toDXGI(v->format),narrow(v->buffer.offset));
    }
    void setVertexBuffers(uint32_t start,const RenderVertexBufferView *v,uint32_t count,const RenderInputSlot *slots) override {
        active();require(start<=32 && count<=32-start && (!count || (v && slots)),"vertex binding range invalid");
        for(uint32_t i=0;i<count;i++){auto &b=as<Buffer>(v[i].buffer.ref);owner(state,b.state);require(v[i].buffer.offset<=b.desc.ByteWidth && v[i].size<=b.desc.ByteWidth-v[i].buffer.offset,"vertex range invalid");auto p=b.native.Get();UINT stride=slots[i].stride,offset=narrow(v[i].buffer.offset);context->IASetVertexBuffers(start+i,1,&p,&stride,&offset);}
    }
    void setViewports(const RenderViewport *v,uint32_t n) override{active();require(n<=16 && (!n||v),"viewport range invalid");D3D11_VIEWPORT out[16]{};for(uint32_t i=0;i<n;i++)out[i]={v[i].x,v[i].y,v[i].width,v[i].height,v[i].minDepth,v[i].maxDepth};context->RSSetViewports(n,out);}
    void setScissors(const RenderRect *r,uint32_t n) override{active();require(n<=16 && (!n||r),"scissor range invalid");D3D11_RECT out[16]{};for(uint32_t i=0;i<n;i++)out[i]={r[i].left,r[i].top,r[i].right,r[i].bottom};context->RSSetScissorRects(n,out);}
    void setFramebuffer(const RenderFramebuffer *base) override {
        active();if(!base){colors.clear();depth.Reset();context->OMSetRenderTargets(0,nullptr,nullptr);return;}auto &f=as<Framebuffer>(base);owner(state,f.state);colors=f.colors;depth=f.depth;ID3D11RenderTargetView *rt[8]{};for(size_t i=0;i<colors.size();i++)rt[i]=colors[i].Get();context->OMSetRenderTargets(static_cast<UINT>(colors.size()),rt,depth.Get());
    }
    void setDepthBias(float,float,float) override{unsupported("dynamic depth bias is unavailable; use pipeline state");}
    void clearColor(uint32_t i,RenderColor color,const RenderRect *,uint32_t count) override{active();require(!count,"partial clear requires a draw on D3D11");require(i<colors.size(),"color attachment missing");context->ClearRenderTargetView(colors[i].Get(),color.rgba);}
    void clearDepthStencil(bool z,bool stencil,float value,uint32_t ref,const RenderRect *,uint32_t count) override{active();require(!count,"partial depth clear requires a draw on D3D11");require(depth!=nullptr,"depth attachment missing");require(std::isfinite(value) && value>=0 && value<=1 && ref<=255,"invalid depth/stencil clear");if(z||stencil)context->ClearDepthStencilView(depth.Get(),(z?D3D11_CLEAR_DEPTH:0)|(stencil?D3D11_CLEAR_STENCIL:0),value,static_cast<UINT8>(ref));}
    void copyBufferRegion(RenderBufferReference dst,RenderBufferReference src,uint64_t size) override {
        active();auto &d=as<Buffer>(dst.ref);auto &s=as<Buffer>(src.ref);owner(state,d.state);owner(state,s.state);
        require(!d.mapped && !s.mapped && dst.offset<=d.desc.ByteWidth && size<=d.desc.ByteWidth-dst.offset && src.offset<=s.desc.ByteWidth && size<=s.desc.ByteWidth-src.offset,"buffer copy out of bounds");
        if(!size)return;require(d.native.Get()!=s.native.Get(),"same-resource copy unsupported");D3D11_BOX b{narrow(src.offset),0,0,narrow(src.offset+size),1,1};context->CopySubresourceRegion(d.native.Get(),0,narrow(dst.offset),0,0,s.native.Get(),0,&b);
    }
    void copyTextureRegion(const RenderTextureCopyLocation &d,const RenderTextureCopyLocation &s,uint32_t x,uint32_t y,uint32_t z,const RenderBox *box) override {
        active();require(d.type==RenderTextureCopyType::SUBRESOURCE && s.type==RenderTextureCopyType::SUBRESOURCE,"buffer/texture footprints require the native interop transfer helpers");auto &dst=as<Texture>(d.texture);auto &src=as<Texture>(s.texture);owner(state,dst.state);owner(state,src.state);
        require(d.subresource.mipLevel<dst.desc.MipLevels && d.subresource.arrayIndex<dst.desc.ArraySize && s.subresource.mipLevel<src.desc.MipLevels && s.subresource.arrayIndex<src.desc.ArraySize && z==0,"texture copy subresource invalid");
        uint32_t sw=std::max(1u,src.desc.Width>>s.subresource.mipLevel),sh=std::max(1u,src.desc.Height>>s.subresource.mipLevel),dw=std::max(1u,dst.desc.Width>>d.subresource.mipLevel),dh=std::max(1u,dst.desc.Height>>d.subresource.mipLevel);
        RenderBox b=box?*box:RenderBox(0,0,sw,sh);require(b.left>=0 && b.top>=0 && b.right>=b.left && b.bottom>=b.top && b.front==0 && b.back==1 && uint32_t(b.right)<=sw && uint32_t(b.bottom)<=sh && x<=dw && uint32_t(b.right-b.left)<=dw-x && y<=dh && uint32_t(b.bottom-b.top)<=dh-y,"texture copy rectangle invalid");
        D3D11_BOX nativeBox{UINT(b.left),UINT(b.top),0,UINT(b.right),UINT(b.bottom),1};context->CopySubresourceRegion(dst.native.Get(),D3D11CalcSubresource(d.subresource.mipLevel,d.subresource.arrayIndex,dst.desc.MipLevels),x,y,z,src.native.Get(),D3D11CalcSubresource(s.subresource.mipLevel,s.subresource.arrayIndex,src.desc.MipLevels),box?&nativeBox:nullptr);
    }
    void copyBuffer(const RenderBuffer *dst,const RenderBuffer *src) override{auto &d=as<Buffer>(dst);auto &s=as<Buffer>(src);require(d.desc.ByteWidth==s.desc.ByteWidth,"buffer copy sizes differ");copyBufferRegion(d.at(0),s.at(0),s.desc.ByteWidth);}
    void copyTexture(const RenderTexture *d,const RenderTexture *s) override{active();auto &dst=as<Texture>(d);auto &src=as<Texture>(s);owner(state,dst.state);owner(state,src.state);require(dst.desc.Width==src.desc.Width && dst.desc.Height==src.desc.Height && dst.desc.ArraySize==src.desc.ArraySize && dst.desc.MipLevels==src.desc.MipLevels && dst.desc.SampleDesc.Count==src.desc.SampleDesc.Count && dst.desc.Format==src.desc.Format,"texture copy shapes/formats differ");context->CopyResource(dst.native.Get(),src.native.Get());}
    void resolveTexture(const RenderTexture *d,const RenderTexture *s) override {
        active();auto &dst=as<Texture>(d);auto &src=as<Texture>(s);owner(state,dst.state);owner(state,src.state);require(src.desc.SampleDesc.Count>1 && dst.desc.SampleDesc.Count==1 && dst.desc.Width==src.desc.Width && dst.desc.Height==src.desc.Height && dst.desc.ArraySize==src.desc.ArraySize && dst.desc.MipLevels==1 && src.desc.MipLevels==1 && dst.format==src.format,"resolve shape invalid");for(UINT i=0;i<src.desc.ArraySize;i++)context->ResolveSubresource(dst.native.Get(),i,src.native.Get(),i,toDXGI(dst.format));
    }
    void resolveTextureRegion(const RenderTexture *,uint32_t,uint32_t,const RenderTexture *,const RenderRect *,RenderResolveMode) override{unsupported("region/mode resolves are unavailable");}
    void buildBottomLevelAS(const RenderAccelerationStructure *,RenderBufferReference,const RenderBottomLevelASBuildInfo &) override{unsupported("raytracing is unavailable");}
    void buildTopLevelAS(const RenderAccelerationStructure *,RenderBufferReference,RenderBufferReference,const RenderTopLevelASBuildInfo &) override{unsupported("raytracing is unavailable");}
    void discardTexture(const RenderTexture *) override{unsupported("explicit texture discard is unavailable");}
    void resetQueryPool(const RenderQueryPool *,uint32_t,uint32_t) override{unsupported("query pools are unavailable");}
    void writeTimestamp(const RenderQueryPool *,uint32_t) override{unsupported("query pools are unavailable");}
};
struct SwapChain;
struct Queue : RenderCommandQueue {
    StatePtr state;RenderCommandListType type;
    Queue(StatePtr s,RenderCommandListType t):state(std::move(s)),type(t){}
    std::unique_ptr<RenderCommandList> createCommandList() override{return std::make_unique<CommandList>(state);}
    std::unique_ptr<RenderSwapChain> createSwapChain(const RenderSwapChainDesc &d) override;
    void executeCommandLists(const RenderCommandList **lists,uint32_t count,RenderCommandSemaphore **waits,uint32_t wn,RenderCommandSemaphore **signals,uint32_t sn,RenderCommandFence *fence) override {
        RECOMP_ZONE;
        require((!count||lists)&&(!wn||waits)&&(!sn||signals),"null submission arrays");
        for(uint32_t i=0;i<count;i++){auto &c=as<CommandList>(lists[i]);owner(state,c.state);require(!c.recording && c.native,"unfinished command list");}
        for(uint32_t i=0;i<wn;i++){auto &s=const_cast<Semaphore &>(as<Semaphore>(waits[i]));owner(state,s.state);require(s.signaled,"semaphore has no preceding signal on the shared D3D11 queue");}
        for(uint32_t i=0;i<sn;i++){auto &s=as<Semaphore>(signals[i]);owner(state,s.state);require(!s.signaled,"semaphore signal has not been consumed");}
        Fence *f=nullptr;if(fence){f=const_cast<Fence *>(&as<Fence>(fence));owner(state,f->state);}
        for(uint32_t i=0;i<wn;i++)const_cast<Semaphore &>(as<Semaphore>(waits[i])).signaled=false;
        for(uint32_t i=0;i<count;i++)state->context->ExecuteCommandList(as<CommandList>(lists[i]).native.Get(),state->borrowed?TRUE:FALSE);
        for(uint32_t i=0;i<sn;i++)const_cast<Semaphore &>(as<Semaphore>(signals[i])).signaled=true;
        if(f){state->context->End(f->query.Get());f->submitted=true;}
    }
    void waitForCommandFence(RenderCommandFence *base) override{auto &f=const_cast<Fence &>(as<Fence>(base));owner(state,f.state);waitFence(f);}
};
struct SwapChain : RenderSwapChain {
    StatePtr state;RenderSwapChainDesc desc;ComPtr<IDXGISwapChain> native;std::unique_ptr<Texture> texture;bool vsync=true;uint32_t width=0,height=0;
    SwapChain(StatePtr s,const RenderSwapChainDesc &d):state(std::move(s)),desc(d) {
        require(d.renderWindow && !d.enablePresentWait && !d.maxFrameLatency && d.textureCount==1,"D3D11 blt swapchain requires one exposed texture, no present-wait/latency option");
        ComPtr<IDXGIDevice> dx;checked(state->device.As(&dx),"get DXGI device");ComPtr<IDXGIAdapter> adapter;checked(dx->GetAdapter(&adapter),"get adapter");ComPtr<IDXGIFactory> factory;checked(adapter->GetParent(IID_PPV_ARGS(&factory)),"get DXGI factory");
        DXGI_SWAP_CHAIN_DESC sd{};sd.BufferDesc.Format=toDXGI(d.format);sd.SampleDesc.Count=1;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=1;sd.OutputWindow=d.renderWindow;sd.Windowed=TRUE;sd.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
        checked(factory->CreateSwapChain(state->device.Get(),&sd,&native),"create swapchain");checked(factory->MakeWindowAssociation(d.renderWindow,DXGI_MWA_NO_ALT_ENTER),"disable implicit Alt+Enter");refresh();
    }
    void refresh(){ComPtr<ID3D11Texture2D> t;checked(native->GetBuffer(0,IID_PPV_ARGS(&t)),"get swapchain texture");texture=std::make_unique<Texture>(state,t.Get(),desc.format);width=texture->desc.Width;height=texture->desc.Height;}
    bool present(uint32_t index,RenderCommandSemaphore **waits,uint32_t count) override {
        require(index==0 && (!count||waits),"invalid present arguments");for(uint32_t i=0;i<count;i++){auto &s=const_cast<Semaphore &>(as<Semaphore>(waits[i]));owner(state,s.state);require(s.signaled,"unsignaled present semaphore");s.signaled=false;}auto hr=native->Present(vsync?1:0,0);checked(hr,"present");if(!state->borrowed){RECOMP_FRAME;}return hr!=DXGI_STATUS_OCCLUDED;
    }
    void wait() override{unsupported("present wait is unavailable");}
    bool resize() override{RECT r{};checked(GetClientRect(desc.renderWindow,&r)?S_OK:E_FAIL,"get client size");if(r.right<=0 || r.bottom<=0)return false;state->context->OMSetRenderTargets(0,nullptr,nullptr);texture.reset();auto hr=native->ResizeBuffers(1,r.right,r.bottom,toDXGI(desc.format),0);refresh();checked(hr,"resize swapchain (release framebuffers/recorded commands first)");return true;}
    bool needsResize() const override{RECT r{};return GetClientRect(desc.renderWindow,&r) && (width!=uint32_t(r.right) || height!=uint32_t(r.bottom));}
    void setVsyncEnabled(bool v) override{vsync=v;}bool isVsyncEnabled() const override{return vsync;}
    uint32_t getWidth() const override{return width;}uint32_t getHeight() const override{return height;}
    RenderTexture *getTexture(uint32_t i) override{require(i==0,"swapchain exposes one backbuffer");return texture.get();}
    uint32_t getTextureCount() const override{return 1;}
    bool acquireTexture(RenderCommandSemaphore *base,uint32_t *index) override{require(index,"null acquired index");*index=0;if(base){auto &s=const_cast<Semaphore &>(as<Semaphore>(base));owner(state,s.state);require(!s.signaled,"acquire semaphore already signaled");s.signaled=true;}return !isEmpty();}
    RenderWindow getWindow() const override{return desc.renderWindow;}bool isEmpty() const override{RECT r{};return !GetClientRect(desc.renderWindow,&r) || r.right<=0 || r.bottom<=0;}
    uint32_t getRefreshRate() const override{unsupported("display timing is unavailable");}
};
std::unique_ptr<RenderSwapChain> Queue::createSwapChain(const RenderSwapChainDesc &d){require(type==RenderCommandListType::DIRECT,"swapchains require a direct queue");return std::make_unique<SwapChain>(state,d);}

D3D11_BLEND blendFactor(RenderBlend b) {
    switch(b){case RenderBlend::ZERO:return D3D11_BLEND_ZERO;case RenderBlend::ONE:return D3D11_BLEND_ONE;
    case RenderBlend::SRC_COLOR:return D3D11_BLEND_SRC_COLOR;case RenderBlend::INV_SRC_COLOR:return D3D11_BLEND_INV_SRC_COLOR;
    case RenderBlend::SRC_ALPHA:return D3D11_BLEND_SRC_ALPHA;case RenderBlend::INV_SRC_ALPHA:return D3D11_BLEND_INV_SRC_ALPHA;
    case RenderBlend::DEST_ALPHA:return D3D11_BLEND_DEST_ALPHA;case RenderBlend::INV_DEST_ALPHA:return D3D11_BLEND_INV_DEST_ALPHA;
    case RenderBlend::DEST_COLOR:return D3D11_BLEND_DEST_COLOR;case RenderBlend::INV_DEST_COLOR:return D3D11_BLEND_INV_DEST_COLOR;
    case RenderBlend::SRC_ALPHA_SAT:return D3D11_BLEND_SRC_ALPHA_SAT;case RenderBlend::BLEND_FACTOR:return D3D11_BLEND_BLEND_FACTOR;
    case RenderBlend::INV_BLEND_FACTOR:return D3D11_BLEND_INV_BLEND_FACTOR;case RenderBlend::SRC1_COLOR:return D3D11_BLEND_SRC1_COLOR;
    case RenderBlend::INV_SRC1_COLOR:return D3D11_BLEND_INV_SRC1_COLOR;case RenderBlend::SRC1_ALPHA:return D3D11_BLEND_SRC1_ALPHA;
    case RenderBlend::INV_SRC1_ALPHA:return D3D11_BLEND_INV_SRC1_ALPHA;default:unsupported("invalid blend factor");}
}
D3D11_COMPARISON_FUNC comparison(RenderComparisonFunction f){require(f>=RenderComparisonFunction::NEVER && f<=RenderComparisonFunction::ALWAYS,"invalid comparison function");return static_cast<D3D11_COMPARISON_FUNC>(f);}
D3D11_DEPTH_STENCILOP_DESC stencil(const RenderStencilFaceDesc &s){require(s.failOp>=RenderStencilOp::KEEP && s.failOp<=RenderStencilOp::DECREMENT_AND_WRAP && s.depthFailOp>=RenderStencilOp::KEEP && s.depthFailOp<=RenderStencilOp::DECREMENT_AND_WRAP && s.passOp>=RenderStencilOp::KEEP && s.passOp<=RenderStencilOp::DECREMENT_AND_WRAP,"invalid stencil operation");return {static_cast<D3D11_STENCIL_OP>(s.failOp),static_cast<D3D11_STENCIL_OP>(s.depthFailOp),static_cast<D3D11_STENCIL_OP>(s.passOp),comparison(s.compareFunction)};}
struct Device : RenderDevice {
    StatePtr state;RenderDeviceDescription description;RenderDeviceCapabilities capabilities;
    explicit Device(StatePtr s):state(std::move(s)) {
        require(state->device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0,"feature level 11.0 required");capabilities.geometryShader=true;capabilities.samplerMirrorClampToEdge=true;capabilities.maxTextureSize=16384;
        ComPtr<IDXGIDevice> dx;checked(state->device.As(&dx),"get DXGI device");ComPtr<IDXGIAdapter> adapter;checked(dx->GetAdapter(&adapter),"get adapter description");DXGI_ADAPTER_DESC d{};checked(adapter->GetDesc(&d),"describe adapter");
        int n=WideCharToMultiByte(CP_UTF8,0,d.Description,-1,nullptr,0,nullptr,nullptr);std::string name(n,'\0');WideCharToMultiByte(CP_UTF8,0,d.Description,-1,name.data(),n,nullptr,nullptr);if(n)name.pop_back();description.name=name;description.vendor=static_cast<RenderDeviceVendor>(d.VendorId);description.dedicatedVideoMemory=d.DedicatedVideoMemory;description.type=d.VendorId==0x1414?RenderDeviceType::CPU:d.DedicatedVideoMemory?RenderDeviceType::DISCRETE:RenderDeviceType::INTEGRATED;
    }
    std::unique_ptr<RenderDescriptorSet> createDescriptorSet(const RenderDescriptorSetDesc &d) override{return std::make_unique<DescriptorSet>(state,d);}
    std::unique_ptr<RenderShader> createShader(const void *p,uint64_t n,const char *,RenderShaderFormat f) override{return std::make_unique<Shader>(p,n,f);}
    std::unique_ptr<RenderSampler> createSampler(const RenderSamplerDesc &d) override {
        require(d.minFilter==RenderFilter::NEAREST || d.minFilter==RenderFilter::LINEAR,"invalid min filter");require(d.magFilter==RenderFilter::NEAREST || d.magFilter==RenderFilter::LINEAR,"invalid mag filter");require(d.mipmapMode==RenderMipmapMode::NEAREST || d.mipmapMode==RenderMipmapMode::LINEAR,"invalid mip filter");
        auto address=[](RenderTextureAddressMode a){require(a>=RenderTextureAddressMode::WRAP && a<=RenderTextureAddressMode::MIRROR_ONCE,"invalid sampler address mode");return static_cast<D3D11_TEXTURE_ADDRESS_MODE>(a);};
        D3D11_SAMPLER_DESC s{};s.Filter=static_cast<D3D11_FILTER>((d.minFilter==RenderFilter::LINEAR?16:0)|(d.magFilter==RenderFilter::LINEAR?4:0)|(d.mipmapMode==RenderMipmapMode::LINEAR?1:0)|(d.comparisonEnabled?128:0));if(d.anisotropyEnabled)s.Filter=d.comparisonEnabled?D3D11_FILTER_COMPARISON_ANISOTROPIC:D3D11_FILTER_ANISOTROPIC;
        require(!d.anisotropyEnabled || (d.maxAnisotropy>=1 && d.maxAnisotropy<=16),"invalid anisotropy");s.MaxAnisotropy=d.anisotropyEnabled?d.maxAnisotropy:1;s.AddressU=address(d.addressU);s.AddressV=address(d.addressV);s.AddressW=address(d.addressW);s.ComparisonFunc=comparison(d.comparisonFunc);s.MipLODBias=d.mipLODBias;s.MinLOD=d.minLOD;s.MaxLOD=d.maxLOD;
        require(d.borderColor>=RenderBorderColor::TRANSPARENT_BLACK && d.borderColor<=RenderBorderColor::OPAQUE_WHITE,"invalid border color");for(int i=0;i<3;i++)s.BorderColor[i]=d.borderColor==RenderBorderColor::OPAQUE_WHITE?1.f:0.f;s.BorderColor[3]=d.borderColor==RenderBorderColor::TRANSPARENT_BLACK?0.f:1.f;
        auto result=std::make_unique<Sampler>();result->state=state;checked(state->device->CreateSamplerState(&s,&result->native),"create sampler");return result;
    }
    std::unique_ptr<RenderPipeline> createComputePipeline(const RenderComputePipelineDesc &d) override {
        RECOMP_ZONE;
        require(!d.specConstantsCount,"specialization constants must be compiled into DXBC");auto &s=as<Shader>(d.computeShader);auto p=std::make_unique<Pipeline>();p->state=state;checked(state->device->CreateComputeShader(s.bytes.data(),s.bytes.size(),nullptr,&p->cs),"create compute shader");return p;
    }
    std::unique_ptr<RenderPipeline> createGraphicsPipeline(const RenderGraphicsPipelineDesc &d) override {
        RECOMP_ZONE;
        require(d.renderTargetCount<=8 && !d.specConstantsCount && !d.logicOpEnabled && !d.dynamicDepthBiasEnabled && !d.multisampling.sampleLocationsEnabled,"unsupported pipeline option");
        auto p=std::make_unique<Pipeline>();p->state=state;auto &vs=as<Shader>(d.vertexShader);checked(state->device->CreateVertexShader(vs.bytes.data(),vs.bytes.size(),nullptr,&p->vs),"create vertex shader");
        if(d.geometryShader){auto &gs=as<Shader>(d.geometryShader);checked(state->device->CreateGeometryShader(gs.bytes.data(),gs.bytes.size(),nullptr,&p->gs),"create geometry shader");}
        if(d.pixelShader){auto &ps=as<Shader>(d.pixelShader);checked(state->device->CreatePixelShader(ps.bytes.data(),ps.bytes.size(),nullptr,&p->ps),"create pixel shader");}
        switch(d.primitiveTopology){case RenderPrimitiveTopology::POINT_LIST:p->topology=D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;break;case RenderPrimitiveTopology::LINE_LIST:p->topology=D3D11_PRIMITIVE_TOPOLOGY_LINELIST;break;case RenderPrimitiveTopology::LINE_STRIP:p->topology=D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;break;case RenderPrimitiveTopology::TRIANGLE_LIST:p->topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;break;case RenderPrimitiveTopology::TRIANGLE_STRIP:p->topology=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;break;default:unsupported("triangle fans require frontend expansion");}
        require(d.inputElementsCount<=32 && (!d.inputElementsCount || d.inputElements) && (!d.inputSlotsCount || d.inputSlots),"input layout invalid");std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for(uint32_t i=0;i<d.inputElementsCount;i++){auto &e=d.inputElements[i];const RenderInputSlot *slot=nullptr;for(uint32_t j=0;j<d.inputSlotsCount;j++)if(d.inputSlots[j].index==e.slotIndex)slot=&d.inputSlots[j];require(slot && e.semanticName && e.slotIndex<32,"input slot missing");require(slot->classification==RenderInputSlotClassification::PER_VERTEX_DATA || slot->classification==RenderInputSlotClassification::PER_INSTANCE_DATA,"invalid input classification");bool instanced=slot->classification==RenderInputSlotClassification::PER_INSTANCE_DATA;elements.push_back({e.semanticName,e.semanticIndex,toDXGI(e.format),e.slotIndex,e.alignedByteOffset,instanced?D3D11_INPUT_PER_INSTANCE_DATA:D3D11_INPUT_PER_VERTEX_DATA,instanced?1u:0u});}
        if(!elements.empty())checked(state->device->CreateInputLayout(elements.data(),static_cast<UINT>(elements.size()),vs.bytes.data(),vs.bytes.size(),&p->input),"create input layout");
        D3D11_BLEND_DESC b{};b.AlphaToCoverageEnable=d.alphaToCoverageEnabled;b.IndependentBlendEnable=TRUE;
        for(uint32_t i=0;i<8;i++){auto v=i<d.renderTargetCount?d.renderTargetBlend[i]:RenderBlendDesc::Copy();if(!v.blendEnabled){auto copy=RenderBlendDesc::Copy();copy.renderTargetWriteMask=v.renderTargetWriteMask;v=copy;}require(v.blendOp>=RenderBlendOperation::ADD && v.blendOp<=RenderBlendOperation::MAX && v.blendOpAlpha>=RenderBlendOperation::ADD && v.blendOpAlpha<=RenderBlendOperation::MAX,"invalid blend operation");auto &r=b.RenderTarget[i];r.BlendEnable=v.blendEnabled;r.SrcBlend=blendFactor(v.srcBlend);r.DestBlend=blendFactor(v.dstBlend);r.BlendOp=static_cast<D3D11_BLEND_OP>(v.blendOp);r.SrcBlendAlpha=blendFactor(v.srcBlendAlpha);r.DestBlendAlpha=blendFactor(v.dstBlendAlpha);r.BlendOpAlpha=static_cast<D3D11_BLEND_OP>(v.blendOpAlpha);r.RenderTargetWriteMask=v.renderTargetWriteMask;}
        checked(state->device->CreateBlendState(&b,&p->blend),"create blend state");
        D3D11_DEPTH_STENCIL_DESC z{};z.DepthEnable=d.depthEnabled;z.DepthWriteMask=d.depthWriteEnabled?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;z.DepthFunc=comparison(d.depthFunction);z.StencilEnable=d.stencilEnabled;z.StencilReadMask=static_cast<UINT8>(d.stencilReadMask);z.StencilWriteMask=static_cast<UINT8>(d.stencilWriteMask);z.FrontFace=stencil(d.stencilFrontFace);z.BackFace=stencil(d.stencilBackFace);p->stencilRef=d.stencilReference;checked(state->device->CreateDepthStencilState(&z,&p->depth),"create depth state");
        require(d.cullMode>=RenderCullMode::NONE && d.cullMode<=RenderCullMode::BACK && (d.frontFace==RenderFrontFace::CLOCKWISE || d.frontFace==RenderFrontFace::COUNTER_CLOCKWISE),"invalid raster winding/culling");D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=static_cast<D3D11_CULL_MODE>(d.cullMode);r.FrontCounterClockwise=d.frontFace==RenderFrontFace::COUNTER_CLOCKWISE;r.DepthBias=d.depthBias;r.DepthBiasClamp=d.depthBiasClamp;r.SlopeScaledDepthBias=d.slopeScaledDepthBias;r.DepthClipEnable=d.depthClipEnabled;r.ScissorEnable=TRUE;r.MultisampleEnable=d.multisampling.sampleCount>1;checked(state->device->CreateRasterizerState(&r,&p->raster),"create raster state");return p;
    }
    std::unique_ptr<RenderPipeline> createRaytracingPipeline(const RenderRaytracingPipelineDesc &,const RenderPipeline *) override{unsupported("raytracing is unavailable");}
    std::unique_ptr<RenderCommandQueue> createCommandQueue(RenderCommandListType t) override{require(t==RenderCommandListType::DIRECT || t==RenderCommandListType::COPY || t==RenderCommandListType::COMPUTE,"invalid queue type");return std::make_unique<Queue>(state,t);}
    std::unique_ptr<RenderBuffer> createBuffer(const RenderBufferDesc &d) override {
        constexpr uint32_t flags=RenderBufferFlag::VERTEX|RenderBufferFlag::INDEX|RenderBufferFlag::STORAGE|RenderBufferFlag::CONSTANT|RenderBufferFlag::FORMATTED|RenderBufferFlag::UNORDERED_ACCESS;
        require(d.size>0 && d.size<=UINT_MAX && !(d.flags&~flags),"unsupported buffer size/flags");D3D11_BUFFER_DESC b{};b.ByteWidth=narrow(d.size);
        if(d.flags&RenderBufferFlag::VERTEX)b.BindFlags|=D3D11_BIND_VERTEX_BUFFER;if(d.flags&RenderBufferFlag::INDEX)b.BindFlags|=D3D11_BIND_INDEX_BUFFER;
        if(d.flags&RenderBufferFlag::CONSTANT){require(d.size%16==0 && d.size<=65536 && d.flags==RenderBufferFlag::CONSTANT,"constant buffer requires 16-byte aligned size and exclusive flag");b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;}
        if(d.flags&(RenderBufferFlag::STORAGE|RenderBufferFlag::FORMATTED))b.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
        if(d.flags&RenderBufferFlag::STORAGE){require(d.size%4==0,"raw storage buffer size must align to four bytes");b.MiscFlags|=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;}
        if(d.flags&RenderBufferFlag::UNORDERED_ACCESS)b.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        switch(d.heapType){case RenderHeapType::DEFAULT:b.Usage=D3D11_USAGE_DEFAULT;break;case RenderHeapType::UPLOAD:require(!b.MiscFlags && !(b.BindFlags&D3D11_BIND_UNORDERED_ACCESS),"GPU storage uploads require a default buffer plus copy");b.Usage=D3D11_USAGE_DYNAMIC;b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;if(!b.BindFlags)b.BindFlags=D3D11_BIND_VERTEX_BUFFER;break;case RenderHeapType::READBACK:require(!d.flags,"readback buffers cannot have shader bindings");b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;break;default:unsupported("heap type unavailable on D3D11");}
        ComPtr<ID3D11Buffer> native;checked(state->device->CreateBuffer(&b,nullptr,&native),"create buffer");return std::make_unique<Buffer>(state,native.Get());
    }
    std::unique_ptr<RenderTexture> createTexture(const RenderTextureDesc &d) override {
        require(d.dimension==RenderTextureDimension::TEXTURE_2D && d.depth==1 && d.width>0 && d.height>0 && d.width<=16384 && d.height<=16384 && d.mipLevels>0 && d.arraySize>0 && !d.multisampling.sampleLocationsEnabled && d.textureArrangement==RenderTextureArrangement::UNKNOWN,"only ordinary 2D/array/cube textures are supported");
        constexpr uint32_t flags=RenderTextureFlag::RENDER_TARGET|RenderTextureFlag::DEPTH_TARGET|RenderTextureFlag::STORAGE|RenderTextureFlag::UNORDERED_ACCESS|RenderTextureFlag::CUBE;require(!(d.flags&~flags),"unknown texture flags");D3D11_TEXTURE2D_DESC t{};t.Width=d.width;t.Height=d.height;t.MipLevels=d.mipLevels;t.ArraySize=d.arraySize;t.Format=toDXGI(d.format);t.SampleDesc.Count=d.multisampling.sampleCount;t.Usage=D3D11_USAGE_DEFAULT;
        require(t.SampleDesc.Count && !(t.SampleDesc.Count&(t.SampleDesc.Count-1)) && t.SampleDesc.Count<=32,"invalid sample count");require(t.SampleDesc.Count==1 || t.MipLevels==1,"MSAA textures cannot have mipmaps");
        if(d.flags&RenderTextureFlag::RENDER_TARGET)t.BindFlags|=D3D11_BIND_RENDER_TARGET;if(d.flags&RenderTextureFlag::DEPTH_TARGET)t.BindFlags|=D3D11_BIND_DEPTH_STENCIL;
        if(d.flags&RenderTextureFlag::STORAGE)t.BindFlags|=D3D11_BIND_SHADER_RESOURCE;if(d.flags&RenderTextureFlag::UNORDERED_ACCESS)t.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        if(d.flags&RenderTextureFlag::CUBE){require(d.arraySize%6==0 && d.width==d.height && t.SampleDesc.Count==1,"cube shape invalid");t.MiscFlags|=D3D11_RESOURCE_MISC_TEXTURECUBE;}
        if((d.flags&RenderTextureFlag::DEPTH_TARGET) && (d.flags&RenderTextureFlag::STORAGE)){switch(d.format){case RenderFormat::D32_FLOAT:t.Format=DXGI_FORMAT_R32_TYPELESS;break;case RenderFormat::D16_UNORM:t.Format=DXGI_FORMAT_R16_TYPELESS;break;case RenderFormat::D32_FLOAT_S8_UINT:t.Format=DXGI_FORMAT_R32G8X24_TYPELESS;break;default:unsupported("depth format unavailable");}}
        ComPtr<ID3D11Texture2D> native;checked(state->device->CreateTexture2D(&t,nullptr,&native),"create texture");return std::make_unique<Texture>(state,native.Get(),d.format);
    }
    std::unique_ptr<RenderAccelerationStructure> createAccelerationStructure(const RenderAccelerationStructureDesc &) override{unsupported("raytracing is unavailable");}
    std::unique_ptr<RenderPool> createPool(const RenderPoolDesc &) override{unsupported("explicit memory pools are unavailable on D3D11");}
    std::unique_ptr<RenderPipelineLayout> createPipelineLayout(const RenderPipelineLayoutDesc &d) override{return std::make_unique<Layout>(state,d);}
    std::unique_ptr<RenderCommandFence> createCommandFence() override{return std::make_unique<Fence>(state);}
    std::unique_ptr<RenderCommandSemaphore> createCommandSemaphore() override{return std::make_unique<Semaphore>(state);}
    std::unique_ptr<RenderFramebuffer> createFramebuffer(const RenderFramebufferDesc &d) override{return std::make_unique<Framebuffer>(state,d);}
    std::unique_ptr<RenderQueryPool> createQueryPool(uint32_t) override{unsupported("query pools are unavailable");}
    void setBottomLevelASBuildInfo(RenderBottomLevelASBuildInfo &,const RenderBottomLevelASMesh *,uint32_t,bool,bool) override{unsupported("raytracing is unavailable");}
    void setTopLevelASBuildInfo(RenderTopLevelASBuildInfo &,const RenderTopLevelASInstance *,uint32_t,bool,bool) override{unsupported("raytracing is unavailable");}
    void setShaderBindingTableInfo(RenderShaderBindingTableInfo &,const RenderShaderBindingGroups &,const RenderPipeline *,RenderDescriptorSet **,uint32_t) override{unsupported("raytracing is unavailable");}
    const RenderDeviceCapabilities &getCapabilities() const override{return capabilities;}const RenderDeviceDescription &getDescription() const override{return description;}
    RenderSampleCounts getSampleCountsSupported(RenderFormat f) const override{UINT mask=0;for(UINT n=1;n<=32;n*=2){UINT q=0;if(SUCCEEDED(state->device->CheckMultisampleQualityLevels(toDXGI(f),n,&q))&&q)mask|=n;}return mask;}
    bool beginCapture() override{return false;}bool endCapture() override{return false;}
};
struct Interface : RenderInterface {
    ComPtr<IDXGIFactory1> factory;std::vector<std::string> names;std::vector<ComPtr<IDXGIAdapter1>> adapters;RenderInterfaceCapabilities capabilities;bool warp,debug;
    Interface(bool w,bool d):warp(w),debug(d){capabilities.shaderFormat=RenderShaderFormat::DXBC;checked(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"create DXGI factory");for(UINT i=0;;i++){ComPtr<IDXGIAdapter1> a;HRESULT hr=factory->EnumAdapters1(i,&a);if(hr==DXGI_ERROR_NOT_FOUND)break;checked(hr,"enumerate adapter");DXGI_ADAPTER_DESC1 desc{};checked(a->GetDesc1(&desc),"describe adapter");if(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)continue;int n=WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,nullptr,0,nullptr,nullptr);std::string s(n,'\0');WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,s.data(),n,nullptr,nullptr);if(n)s.pop_back();names.push_back(std::move(s));adapters.push_back(std::move(a));}if(warp)names={"WARP"};}
    std::unique_ptr<RenderDevice> createDevice(const std::string &preferred) override {
        IDXGIAdapter *adapter=nullptr;if(!preferred.empty()){auto it=std::find(names.begin(),names.end(),preferred);require(it!=names.end(),"requested adapter not found");if(!warp)adapter=adapters[it-names.begin()].Get();}
        auto s=std::make_shared<State>();checked(recomp_d3d11_create_device(adapter,warp,debug?D3D11_CREATE_DEVICE_DEBUG:0,&s->device,&s->context),"create D3D11 device");return std::make_unique<Device>(s);
    }
    const std::vector<std::string> &getDeviceNames() const override{return names;}const RenderInterfaceCapabilities &getCapabilities() const override{return capabilities;}
};
} // anonymous namespace
std::unique_ptr<RenderInterface> D3D11CreateRenderInterface(bool warp,bool debug){return std::make_unique<Interface>(warp,debug);}
std::unique_ptr<RenderDevice> D3D11WrapDevice(ID3D11Device *device,ID3D11DeviceContext *context){require(device && context && context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,"borrow an immediate context");ComPtr<ID3D11Device> owner;context->GetDevice(&owner);require(owner.Get()==device,"device/context mismatch");auto s=std::make_shared<State>();s->device=device;s->context=context;s->borrowed=true;return std::make_unique<Device>(s);}
std::unique_ptr<RenderCommandList> D3D11CreateImmediateCommandList(RenderDevice *base) {
    auto &d=as<Device>(base);return std::make_unique<CommandList>(d.state,true);
}
void D3D11CopyNativeTextureRegion(RenderCommandList *base,ID3D11Texture2D *dst,uint32_t dstSub,
    uint32_t x,uint32_t y,uint32_t z,ID3D11Texture2D *src,uint32_t srcSub,const D3D11_BOX *box) {
    auto &cmd=const_cast<CommandList &>(as<CommandList>(base));require(cmd.immediate,"native transfers require immediate interop");
    Texture d(cmd.state,dst,RenderFormat::UNKNOWN),s(cmd.state,src,RenderFormat::UNKNOWN);
    require(dstSub<d.desc.MipLevels*d.desc.ArraySize && srcSub<s.desc.MipLevels*s.desc.ArraySize,"native texture subresource invalid");
    auto dl=RenderTextureCopyLocation::Subresource(&d,dstSub%d.desc.MipLevels,dstSub/d.desc.MipLevels);
    auto sl=RenderTextureCopyLocation::Subresource(&s,srcSub%s.desc.MipLevels,srcSub/s.desc.MipLevels);
    RenderBox b;if(box)b=RenderBox(box->left,box->top,box->right,box->bottom,box->front,box->back);
    cmd.copyTextureRegion(dl,sl,x,y,z,box?&b:nullptr);
}
std::unique_ptr<RenderBuffer> D3D11WrapBuffer(RenderDevice *base,ID3D11Buffer *buffer){auto &d=as<Device>(base);return std::make_unique<Buffer>(d.state,buffer);}
std::unique_ptr<RenderTexture> D3D11WrapTexture2D(RenderDevice *base,ID3D11Texture2D *texture,RenderFormat format){auto &d=as<Device>(base);return std::make_unique<Texture>(d.state,texture,format);}
ID3D11Device *D3D11GetDevice(const RenderDevice *base){return as<Device>(base).state->device.Get();}
ID3D11DeviceContext *D3D11GetContext(const RenderDevice *base){return as<Device>(base).state->context.Get();}
ID3D11Buffer *D3D11GetBuffer(const RenderBuffer *base){return as<Buffer>(base).native.Get();}
ID3D11Texture2D *D3D11GetTexture2D(const RenderTexture *base){return as<Texture>(base).native.Get();}
} // namespace plume
