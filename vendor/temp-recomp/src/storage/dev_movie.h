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
// Developer-only movie selection. Caller serializes Remap; ordinary play is inert.
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace kernel {
class DeveloperMovieSelection {
    std::string selected_;
    std::vector<std::string> target_,source_;
    static char Fold(char c){return c>='A'&&c<='Z'?char(c+32):c;}
    static bool Same(std::string_view a,std::string_view b){
        if(a.size()!=b.size())return false;
        for(size_t i=0;i<a.size();++i)if(Fold(a[i])!=Fold(b[i]))return false;
        return true;
    }
public:
    void Select(std::string_view path){
        if(path.empty()||path.size()>240)throw std::invalid_argument("use a disc-relative .bik path");
        std::vector<std::string>parts;std::string current;
        for(char c:path){
            if(c=='/'||c=='\\'){
                if(current.empty()||current=="."||current=="..")throw std::invalid_argument("invalid movie path component");
                parts.push_back(current);current.clear();
            }else{
                if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))throw std::invalid_argument("movie path must be a relative ASCII disc filename");
                current+=c;
            }
        }
        if(current.empty()||current=="."||current==".."||current.size()<5||!Same(std::string_view(current).substr(current.size()-4),".bik"))throw std::invalid_argument("movie must end in .bik");
        parts.push_back(current);std::string normalized;
        for(const auto&part:parts){if(!normalized.empty())normalized+='\\';normalized+=part;}
        target_=std::move(parts);selected_=std::move(normalized);source_.clear();
    }
    bool Enabled()const{return !selected_.empty();}
    const std::string&Path()const{return selected_;}
    void Clear(){selected_.clear();target_.clear();source_.clear();}
    bool Remap(std::vector<std::string>&parts){
        if(!Enabled()||parts.empty())return false;
        const auto&name=parts.back();
        if(name.size()<5||!Same(std::string_view(name).substr(name.size()-4),".bik"))return false;
        if(source_.empty())source_=parts;
        if(parts.size()!=source_.size())return false;
        for(size_t i=0;i<parts.size();++i)if(!Same(parts[i],source_[i]))return false;
        parts=target_;return true;
    }
};
inline DeveloperMovieSelection&DeveloperMovie(){static DeveloperMovieSelection value;return value;}
}
