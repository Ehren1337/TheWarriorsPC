#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "keyboard_pad.h"
#include <filesystem>
#include <fstream>
#include <mutex>

namespace temp_recomp {
inline Key KeyFromWin32(WPARAM value,LPARAM flags){
    if(value>='A'&&value<='Z')return Key(unsigned(Key::A)+unsigned(value-'A'));
    if(value>='1'&&value<='9')return Key(unsigned(Key::Digit1)+unsigned(value-'1'));
    if(value=='0')return Key::Digit0;
    if(value>=VK_NUMPAD1&&value<=VK_NUMPAD9)return Key(unsigned(Key::Num1)+unsigned(value-VK_NUMPAD1));
    const bool extended=(uintptr_t(flags)&(1u<<24))!=0;
    switch(value){
    case VK_NUMPAD0:return Key::Num0;
    case VK_UP:return Key::Up;case VK_DOWN:return Key::Down;case VK_LEFT:return Key::Left;case VK_RIGHT:return Key::Right;
    case VK_RETURN:return extended?Key::NumEnter:Key::Return;
    case VK_ESCAPE:return Key::Escape;case VK_BACK:return Key::Backspace;case VK_TAB:return Key::Tab;case VK_SPACE:return Key::Space;
    case VK_MULTIPLY:return Key::NumMultiply;case VK_DIVIDE:return Key::NumDivide;case VK_ADD:return Key::NumPlus;
    case VK_SUBTRACT:return Key::NumMinus;case VK_DECIMAL:return Key::NumDecimal;
    case VK_CONTROL:return extended?Key::RightControl:Key::LeftControl;
    case VK_MENU:return extended?Key::RightAlt:Key::LeftAlt;
    case VK_SHIFT:return ((uintptr_t(flags)>>16)&255)==0x36?Key::RightShift:Key::LeftShift;
    case VK_LCONTROL:return Key::LeftControl;case VK_RCONTROL:return Key::RightControl;
    case VK_LMENU:return Key::LeftAlt;case VK_RMENU:return Key::RightAlt;
    case VK_LSHIFT:return Key::LeftShift;case VK_RSHIFT:return Key::RightShift;
    default:return Key::None;
    }
}
struct ForegroundKeyboardWindow {
    bool operator()(HWND window) const {return window&&GetForegroundWindow()==window&&!IsIconic(window);}
};
// The foreground-query policy is a compile-time fixture seam. Real callers use
// the default OS query. Events come only from the attached window's WndProc;
// no system-wide key hooks, GetAsyncKeyState, focus activation or input injection.
template<class Focus=ForegroundKeyboardWindow> class Win32KeyboardPad {
    mutable std::mutex mutex_;
    KeyboardPad keyboard_;
    HWND window_=nullptr;
    bool modal_=false;
    Focus focus_;
public:
    explicit Win32KeyboardPad(Focus focus={}):focus_(focus){}
    bool Load(const std::filesystem::path& path,std::string& error){
        std::error_code ec;auto bytes=std::filesystem::file_size(path,ec);
        if(ec||bytes>8192){error="Cannot read keyboard.ini (maximum 8192 bytes)";return false;}
        std::ifstream input(path,std::ios::binary);std::string text(size_t(bytes),'\0');
        if(!input||!input.read(text.data(),std::streamsize(text.size()))||input.peek()!=std::char_traits<char>::eof()){error="Cannot read stable keyboard.ini";return false;}
        KeyboardBindings bindings;if(!ParseKeyboardIni(text,bindings,error))return false;
        std::lock_guard lock(mutex_);keyboard_.Configure(bindings);return true;
    }
    void Bind(HWND window){std::lock_guard lock(mutex_);window_=window;modal_=false;keyboard_.Focus(focus_(window));}
    bool Message(HWND window,UINT message,WPARAM key,LPARAM flags,bool captured){
        std::lock_guard lock(mutex_);if(!window_||window!=window_)return false;
        keyboard_.Capture(captured||modal_);
        if(message==WM_KILLFOCUS||(message==WM_ACTIVATE&&LOWORD(key)==WA_INACTIVE)||
           (message==WM_ACTIVATEAPP&&!key)||message==WM_CANCELMODE)keyboard_.Focus(false);
        if(message==WM_ENTERMENULOOP||message==WM_ENTERSIZEMOVE){modal_=true;keyboard_.Capture(true);}
        if(message==WM_EXITMENULOOP||message==WM_EXITSIZEMOVE){modal_=false;keyboard_.Capture(captured);}
        if(message==WM_SETFOCUS)keyboard_.Focus(focus_(window));
        if(message==WM_DESTROY){keyboard_.Focus(false);window_=nullptr;return false;}
        const bool down=message==WM_KEYDOWN||message==WM_SYSKEYDOWN;
        if(!down&&message!=WM_KEYUP&&message!=WM_SYSKEYUP)return false;
        const Key physical=KeyFromWin32(key,flags);
        const bool active=focus_(window)&&!captured&&!modal_;
        keyboard_.Focus(active);keyboard_.Event(physical,down,(uintptr_t(flags)&(1u<<30))!=0);
        // Bound Alt is a pad button. Keep Alt+F4/other system keys on their
        // normal path while preventing Alt alone from opening a system menu.
        return active&&keyboard_.Enabled()&&keyboard_.Bound(physical)&&
            (physical==Key::LeftAlt||physical==Key::RightAlt)&&
            (message==WM_SYSKEYDOWN||message==WM_SYSKEYUP);
    }
    template<class Pad> void Merge(int port,Pad& pad,bool captured){
        std::lock_guard lock(mutex_);keyboard_.Focus(focus_(window_));keyboard_.Capture(captured||modal_);keyboard_.Merge(port,pad);
    }
    bool Enabled() const {std::lock_guard lock(mutex_);return keyboard_.Enabled();}
    unsigned BindingCount() const {std::lock_guard lock(mutex_);return keyboard_.BindingCount();}
};
}
