/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from runtime/xdk/inline_vertex_selection.h.
#pragma once
#include <cstdint>
#include <stdexcept>
namespace xdk {
// Reviewed fixed mode4 and programmable mode6;context-write0 remains required.
// A start write selects an entry without overriding an explicit fixed mode.
class InlineVertexSelection {
 uint32_t entry_=0;bool source_=false,pending_=false,mode_known_=false;
public:
 void Reset(){entry_=0;source_=pending_=mode_known_=false;}
 void Mode(uint32_t mode){if(mode!=4&&mode!=6)throw std::invalid_argument("Unsupported source vertex execution mode");mode_known_=true;source_=mode==6;pending_=true;}
 void Context(uint32_t value){if(value)throw std::invalid_argument("Source state/read-write vertex execution is unsupported");}
 void Start(uint32_t entry){if(entry>=136)throw std::out_of_range("Source vertex entry exceeds136 slots");entry_=entry;if(!mode_known_)source_=true;pending_=true;}
 bool Source()const{return source_;}
 bool Pending()const{return pending_;}
 uint32_t Entry()const{return entry_;}
 void Published(){pending_=false;}
 void Redeclared(){pending_=true;} // Same mode and entry, new declaration.
 void ApiSelected(uint32_t entry){if(entry>=136)throw std::out_of_range("Native API vertex entry exceeds136 slots");entry_=entry;pending_=false;mode_known_=false;}
};
}
