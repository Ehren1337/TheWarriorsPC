// Optional explicit capture; RenderDoc is not linked or loaded in normal play.
#pragma once
#include <d3d11.h>
#include <string>
struct RENDERDOC_API_1_7_0;
void renderdoc_initialize();
void renderdoc_request();
class RenderdocCapture {
    ID3D11Device *device;bool active=false,keyDown=false;uint64_t frame=0;
public:
    explicit RenderdocCapture(ID3D11Device *d):device(d){}
    ~RenderdocCapture();
    bool capturing()const{return active;}
    // Same serialized renderer thread, between completed command-stream frames.
    std::string boundary(uint64_t completedFrame);
};
