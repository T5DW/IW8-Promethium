#pragma once
#include "common.hpp"
#include <cctype>
#include <memory>
#include <sstream>
namespace overlay {
inline std::string lower(std::string_view s){std::string result(s);for(auto& c:result)if(c>='A'&&c<='Z')c=char(c+32);return result;}
struct Entry {std::string name,description,current,reset,domain;bool command=false,available=false;std::vector<std::string> arguments;};
using Entries=std::vector<Entry>;
inline std::string quoted(const std::string& s){return s.empty()?"\"\"":s;}
inline std::string default_text(const Entry& e){return e.available?quoted(e.reset):"not registered yet";}
inline std::string current_text(const Entry& e){return e.available?quoted(e.current):"not registered yet";}
inline constexpr std::array<const char*,16> color_names{"con_inputBoxColor","con_inputTitleColor","con_inputTextColor","con_inputHintBoxColor","con_inputHintDescColor","con_inputHintDescUnavailableColor","con_inputCmdMatchColor","con_inputDvarMatchColor","con_inputDvarValueColor","con_inputDvarInactiveValueColor","con_outputWindowColor","con_outputBarColor","con_outputSliderColor","con_outputTextColor","con_inputGhostColor","con_inputSelectedColor"};
using Colors=std::array<std::array<float,4>,16>;
// Slot 1 is the IW8-Promethium name: dark blue.
inline constexpr Colors default_colors{{{.2f,.2f,.2f,.9f},{.09f,.18f,.82f,1},{1,1,1,1},{.3f,.3f,.3f,1},{1,1,1,1},{.66f,.66f,.66f,1},{.8f,.8f,1,1},{1,1,.8f,1},{1,1,.8f,1},{.8f,.8f,.8f,1},{.25f,.25f,.25f,.85f},{.5f,.5f,.5f,.6f},{1,1,1,1},{1,1,1,1},{.5f,.5f,.5f,1},{1,.8f,.3f,1}}};
struct Model {
    std::mutex mutex;std::deque<std::string> output,pending;std::vector<std::string> history;
    std::shared_ptr<const Entries> entries=std::make_shared<const Entries>(); // replaced whole, never edited
    Colors colors=default_colors;
    std::atomic<bool> output_visible{false},refresh{true};std::atomic<std::uint64_t> reset_input{0};
    void log(std::string_view text){
        const std::lock_guard<std::mutex> lock(mutex);
        while(!text.empty()){const auto n=text.find('\n');auto line=text.substr(0,n);if(!line.empty())output.emplace_back(line.substr(0,1024));if(n==std::string_view::npos)break;text.remove_prefix(n+1);}
        while(output.size()>8192)output.pop_front();
    }
};
inline Model& model(){static Model* value=new Model;return *value;}
inline std::vector<Entry> matches(const Entries& entries,std::string_view query){
    const auto key=lower(query);std::vector<Entry> result;if(key.empty())return result;
    std::vector<const Entry*> inner;
    for(const auto& entry:entries){const auto at=lower(entry.name).find(key);if(at==0)result.push_back(entry);else if(at!=std::string::npos)inner.push_back(&entry);}
    for(const auto* e:inner)result.push_back(*e);
    return result;
}
}
