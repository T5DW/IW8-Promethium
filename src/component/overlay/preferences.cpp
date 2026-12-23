// Console colours, kept in IW8-Promethium/console.cfg next to
// the game as plain "name r g b a" lines.
#include "preferences.hpp"
#include <cmath>
#include <fstream>
namespace overlay::preferences {
namespace fs=std::filesystem;
namespace {
const fs::path root="IW8-Promethium",file=root/"console.cfg",fonts=root/"fonts";
int slot(std::string name){
    name=lower(name);
    if(name=="title")name="con_inputtitlecolor";else if(name=="input")name="con_inputboxcolor";else if(name=="output")name="con_outputwindowcolor";else if(name=="text")name="con_outputtextcolor";
    for(std::size_t i=0;i<color_names.size();++i)if(lower(color_names[i])==name)return static_cast<int>(i);
    return -1;
}
bool parse(std::istream& in,std::array<float,4>& c){
    std::array<float,4> v{0,0,0,1};int n=0;float f;while(n<4&&in>>f){if(!std::isfinite(f)||f<0||f>1)return false;v[n++]=f;}
    if(n<3)return false;
    c=v;return true;
}
void save(){
    auto& m=model();std::error_code ec;fs::create_directories(fonts,ec);std::ofstream out(file,std::ios::trunc);
    if(!out){con_log("Could not write %s",file.string().c_str());return;}
    const std::lock_guard<std::mutex> lock(m.mutex);
    for(std::size_t i=0;i<color_names.size();++i){out<<color_names[i];for(const auto v:m.colors[i])out<<' '<<v;out<<"\n";}
}
}
void load(){
    auto& m=model();std::ifstream in(file);if(!in)return;
    const std::lock_guard<std::mutex> lock(m.mutex);
    for(std::string line;std::getline(in,line);){
        std::istringstream s(line);std::string name;s>>name;
        if(name=="output")continue; // older files stored the panel state; it now always starts hidden
        if(const int i=slot(name);i>=0)parse(s,m.colors[i]);
    }
}
bool command(std::string_view line){
    std::istringstream in{std::string(line)};std::string name;in>>name;const auto verb=lower(name);
    if(verb=="console_save"){save();con_log("Console settings saved");return true;}
    if(verb=="console_reload"){load();con_log("Console settings loaded");return true;}
    if(verb=="console_color"&&!(in>>name)){con_log("console_color <title|text|input|output|con_...Color> r g b [a]   (0 to 1)");return true;}
    const int i=slot(name);
    if(i<0||(verb!="console_color"&&verb.rfind("con_",0)!=0)){if(verb!="console_color")return false;con_log("Unknown console color '%s'",name.c_str());return true;}
    auto& m=model();std::array<float,4> c;{const std::lock_guard<std::mutex> lock(m.mutex);c=m.colors[i];}
    std::string rest;std::getline(in,rest);std::istringstream values(rest);
    if(rest.find_first_not_of(" \t")==std::string::npos){con_log("%s = %g %g %g %g",color_names[i],c[0],c[1],c[2],c[3]);return true;}
    if(!parse(values,c)){con_log("Colors are r g b [a], each from 0 to 1");return true;}
    {const std::lock_guard<std::mutex> lock(m.mutex);m.colors[i]=c;}
    save();return true;
}
void toggle_output(){auto& v=model().output_visible;v=!v.load();}
fs::path font(){
    std::error_code ec;fs::path best;
    for(const auto& e:fs::directory_iterator(fonts,ec)){const auto x=lower(e.path().extension().string());if((x==".ttf"||x==".otf")&&(best.empty()||e.path()<best))best=e.path();}
    return best;
}
}
