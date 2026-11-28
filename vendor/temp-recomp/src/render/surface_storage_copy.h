#pragma once
#include "native_surface_storage.h"
#include "surface_copy.h"
namespace temp_recomp {
inline CopyReadView SurfaceReadView(const gpu::SurfaceStorage&s){return {s.layout,s.image.bytes.first(s.copy_bytes)};}
inline CopyWriteView SurfaceWriteView(const gpu::SurfaceStorage&s){return {s.layout,s.writable?std::span<uint8_t>{const_cast<uint8_t*>(s.image.bytes.data()),s.copy_bytes}:std::span<uint8_t>{}};}
inline bool CanCopySurfaceStorage(const gpu::SurfaceStorage&a,const gpu::SurfaceStorage&b){
    return gpu::ValidSurfaceStorage(a)&&gpu::ValidSurfaceStorage(b)&&CanCopySurfacePixels(SurfaceReadView(a),SurfaceWriteView(b));
}
inline bool CopySurfaceStorage(const gpu::SurfaceStorage&a,const gpu::SurfaceStorage&b,gpu::CopyRegions regions){
    return CanCopySurfaceStorage(a,b)&&CopySurfacePixels(SurfaceReadView(a),SurfaceWriteView(b),regions);
}
} // namespace temp_recomp
