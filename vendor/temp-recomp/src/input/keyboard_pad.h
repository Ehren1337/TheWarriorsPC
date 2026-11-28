#pragma once
// Fixed keyboard-to-pad mapping. Key identifiers use USB HID keyboard usages;
// a platform adapter supplies events. No OS calls, polling, heap state or timers.
#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <string_view>

namespace temp_recomp {
enum class Key : uint16_t {
    None=0,A=4,Z=29,Digit1=30,Digit0=39,Return=40,Escape=41,Backspace=42,Tab=43,Space=44,
    Right=79,Left=80,Down=81,Up=82,NumDivide=84,NumMultiply=85,NumMinus=86,NumPlus=87,
    NumEnter=88,Num1=89,Num9=97,Num0=98,NumDecimal=99,
    LeftControl=224,LeftShift=225,LeftAlt=226,RightControl=228,RightShift=229,RightAlt=230,
    Control=256,Shift=257,Alt=258
};
inline std::string_view TrimKeyText(std::string_view text) {
    const auto first=text.find_first_not_of(" \t\r");
    if(first==text.npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r")-first+1);
}
inline bool KeyTextEqual(std::string_view a,std::string_view b) {
    if(a.size()!=b.size())return false;
    for(size_t i=0;i<a.size();++i){auto lower=[](char c){return c>='A'&&c<='Z'?char(c-'A'+'a'):c;};if(lower(a[i])!=lower(b[i]))return false;}
    return true;
}
inline bool ParseKey(std::string_view text,Key& result) {
    text=TrimKeyText(text);
    if(text.size()>=9&&KeyTextEqual(text.substr(0,9),"Keyboard/"))text.remove_prefix(9);
    if(text.empty()){result=Key::None;return true;}
    if(text.size()==1){
        char c=text[0];if(c>='a'&&c<='z')c=char(c-'a'+'A');
        if(c>='A'&&c<='Z'){result=Key(unsigned(Key::A)+unsigned(c-'A'));return true;}
        if(c>='1'&&c<='9'){result=Key(unsigned(Key::Digit1)+unsigned(c-'1'));return true;}
        if(c=='0'){result=Key::Digit0;return true;}
    }
    if(text.size()==7&&KeyTextEqual(text.substr(0,6),"Numpad")&&text[6]>='0'&&text[6]<='9'){
        result=text[6]=='0'?Key::Num0:Key(unsigned(Key::Num1)+unsigned(text[6]-'1'));return true;
    }
    struct Named {std::string_view name;Key key;};
    static constexpr Named names[]={
        {"Up",Key::Up},{"Down",Key::Down},{"Left",Key::Left},{"Right",Key::Right},
        {"Return",Key::Return},{"Enter",Key::Return},{"Tab",Key::Tab},{"Space",Key::Space},
        {"Escape",Key::Escape},{"Backspace",Key::Backspace},{"Alt",Key::Alt},
        {"Control",Key::Control},{"Ctrl",Key::Control},{"Shift",Key::Shift},
        {"LeftAlt",Key::LeftAlt},{"RightAlt",Key::RightAlt},{"LeftControl",Key::LeftControl},
        {"RightControl",Key::RightControl},{"LeftShift",Key::LeftShift},{"RightShift",Key::RightShift},
        {"NumpadPlus",Key::NumPlus},{"NumpadMinus",Key::NumMinus},{"NumpadMultiply",Key::NumMultiply},
        {"NumpadDivide",Key::NumDivide},{"NumpadDecimal",Key::NumDecimal},{"NumpadEnter",Key::NumEnter}};
    for(const auto& name:names)if(KeyTextEqual(text,name.name)){result=name.key;return true;}
    return false;
}
inline constexpr std::array<std::string_view,24> kPadActions={
    "Up","Down","Left","Right","Start","Back","LeftStick","RightStick",
    "A","B","X","Y","Black","White","LeftTrigger","RightTrigger",
    "LeftStickLeft","LeftStickRight","LeftStickDown","LeftStickUp",
    "RightStickLeft","RightStickRight","RightStickDown","RightStickUp"};
struct KeyboardBindings {
    std::array<Key,24> keys{};
    bool enabled=true;
    unsigned Count() const {unsigned n=0;for(auto key:keys)n+=key!=Key::None;return n;}
};
// Transactional parse: a rejected file never replaces a working mapping.
inline bool ParseKeyboardIni(std::string_view text,KeyboardBindings& result,std::string& error) {
    auto fail=[&](unsigned line,std::string_view why){error="keyboard.ini line "+std::to_string(line)+": "+std::string(why);return false;};
    if(text.size()>8192)return fail(0,"file exceeds 8192 bytes");
    if(text.starts_with("\xEF\xBB\xBF"))text.remove_prefix(3);
    KeyboardBindings parsed;std::bitset<24> seen;bool seen_enabled=false;unsigned section=0,line_number=0;
    while(!text.empty()){
        ++line_number;auto end=text.find('\n');auto line=TrimKeyText(text.substr(0,end));
        text=end==text.npos?std::string_view{}:text.substr(end+1);
        line=TrimKeyText(line.substr(0,line.find_first_of(";#")));
        if(line.empty())continue;
        if(line.size()>256)return fail(line_number,"line exceeds 256 bytes");
        if(line.front()=='['){
            if(line.back()!=']')return fail(line_number,"invalid section");
            auto name=TrimKeyText(line.substr(1,line.size()-2));
            if(KeyTextEqual(name,"Keyboard"))section=1;
            else if(KeyTextEqual(name,"Bindings"))section=2;
            else return fail(line_number,"unknown section");
            continue;
        }
        auto equal=line.find('=');if(equal==line.npos)return fail(line_number,"expected name = value");
        auto name=TrimKeyText(line.substr(0,equal)),value=TrimKeyText(line.substr(equal+1));
        if(section==1&&KeyTextEqual(name,"Enabled")){
            if(seen_enabled||(value!="0"&&value!="1"))return fail(line_number,"Enabled must occur once and be 0 or 1");
            seen_enabled=true;parsed.enabled=value=="1";continue;
        }
        if(section!=2)return fail(line_number,"unknown setting or missing section");
        unsigned action=0;while(action<kPadActions.size()&&!KeyTextEqual(name,kPadActions[action]))++action;
        if(action==kPadActions.size()||seen[action])return fail(line_number,"unknown or repeated action");
        if(!ParseKey(value,parsed.keys[action]))return fail(line_number,"unsupported key name");
        seen.set(action);
    }
    result=parsed;error.clear();return true;
}

class KeyboardPad {
    KeyboardBindings bindings_{};
    std::bitset<256> down_{};
    uint8_t binding_count_=0;
    bool focused_=false,captured_=false;
    bool Physical(Key key) const {auto n=unsigned(key);return n&&n<down_.size()&&down_[n];}
    bool Down(Key key) const {
        if(key==Key::Alt)return Physical(Key::LeftAlt)||Physical(Key::RightAlt);
        if(key==Key::Control)return Physical(Key::LeftControl)||Physical(Key::RightControl);
        if(key==Key::Shift)return Physical(Key::LeftShift)||Physical(Key::RightShift);
        if(key==Key::Return)return Physical(Key::Return)||Physical(Key::NumEnter);
        return Physical(key);
    }
public:
    void Configure(const KeyboardBindings& bindings){bindings_=bindings;binding_count_=uint8_t(bindings.Count());down_.reset();focused_=captured_=false;}
    void Focus(bool value){if(focused_!=value)down_.reset();focused_=value;}
    void Capture(bool value){if(captured_!=value)down_.reset();captured_=value;}
    bool Enabled() const {return bindings_.enabled&&binding_count_!=0;}
    unsigned BindingCount() const {return binding_count_;}
    bool Bound(Key physical) const {
        for(auto key:bindings_.keys){
            if(key!=Key::None&&key==physical)return true;
            if(key==Key::Alt&&(physical==Key::LeftAlt||physical==Key::RightAlt))return true;
            if(key==Key::Control&&(physical==Key::LeftControl||physical==Key::RightControl))return true;
            if(key==Key::Shift&&(physical==Key::LeftShift||physical==Key::RightShift))return true;
            if(key==Key::Return&&physical==Key::NumEnter)return true;
        }
        return false;
    }
    void Event(Key key,bool down,bool repeated=false){
        const auto n=unsigned(key);if(!n||n>=down_.size())return;
        if(!down){down_.reset(n);return;}
        if(!Enabled()||!focused_||captured_||(repeated&&!down_[n]))return;
        down_.set(n);
    }
    // Pad-like reports: connected, buttons, analog[8], lx/ly/rx/ry. Port zero
    // stays connected across focus loss; only keyboard contributions are gated.
    template<class Pad> void Merge(int port,Pad& p) const {
        if(port!=0||!Enabled())return;
        p.connected=true;if(!focused_||captured_)return;
        for(unsigned i=0;i<8;++i)if(Down(bindings_.keys[i]))p.buttons|=uint16_t(1u<<i);
        for(unsigned i=8;i<16;++i)if(Down(bindings_.keys[i]))p.analog[i-8]=255;
        int16_t* axes[]={&p.lx,&p.ly,&p.rx,&p.ry};
        for(unsigned axis=0;axis<4;++axis){
            const bool neg=Down(bindings_.keys[16+axis*2]),pos=Down(bindings_.keys[17+axis*2]);
            if(neg||pos)*axes[axis]=int16_t((int(pos)-int(neg))*32767);
        }
    }
};
}
