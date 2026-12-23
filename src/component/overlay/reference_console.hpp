#pragma once
#include "version.hpp"
#include "model.hpp"
#include <functional>
#include <cmath>

namespace overlay::reference {
inline constexpr const char* title=CLIENT_TITLE;
inline constexpr std::size_t input_limit=255,hint_limit=24;
using Color=std::array<float,4>;
inline constexpr Color white{1,1,1,1},yellow{.9f,.9f,0,1},highlight{1,1,1,.12f};
struct Event { enum Kind{Character,Key,Wheel} kind;unsigned value=0;bool control=false,shift=false; };
struct Draw {enum Kind{Rectangle,Text,Cursor} kind;float x=0,y=0,w=0,h=0;Color color{};std::string text;int cursor=-1;};
struct State {
    std::string input;std::size_t cursor=0;int history=-1,selected=-1;std::string completion_base;
    std::vector<Entry> completion_matches;std::size_t completion_start=0;
    std::size_t output_offset=0,previous_output_size=0;std::uint64_t reset_seen=0;
    void invalidate(){selected=-1;completion_base.clear();completion_matches.clear();}
    void clear(){input.clear();cursor=0;history=-1;invalidate();}
    void insert(std::string_view value){for(unsigned char c:value){if(c<32||c>126||c=='`'||c=='~')continue;if(input.size()>=input_limit)break;input.insert(input.begin()+static_cast<std::ptrdiff_t>(cursor++),static_cast<char>(c));}invalidate();}
};
struct Query {std::string command,word;std::size_t start=0;int argument=0;std::vector<Entry> found;Entry details;bool has_details=false;};
inline Query query(std::string_view input,const std::vector<Entry>& entries){
    Query q;const auto space=input.find_first_of(" \t");q.command=std::string(input.substr(0,space));
    if(space==std::string_view::npos){q.word=std::string(input);q.found=matches(entries,input);}
    else {
        q.argument=1;q.start=space+1;
        bool quote=false,escape=false;for(std::size_t i=space+1;i<input.size();++i){const char c=input[i];if(c=='"'&&!escape)quote=!quote;if(!quote&&(c==' '||c=='\t'))q.start=i+1;escape=c=='\\'&&!escape;}
        q.word=std::string(input.substr(q.start));
    }
    const auto name=lower(q.argument?q.command:q.found.size()==1?q.found[0].name:std::string{});
    for(const auto& item:entries)if(!item.command&&lower(item.name)==name){q.details=item;q.has_details=true;break;}
    if(q.argument&&q.has_details){
        std::vector<std::string> values=q.details.arguments;if(values.empty()){if(!q.details.current.empty())values.push_back(q.details.current);if(!q.details.reset.empty()&&q.details.reset!=q.details.current)values.push_back(q.details.reset);}
        for(const auto& value:values)if(lower(value).compare(0,q.word.size(),lower(q.word))==0){Entry e;e.name=value;e.available=true;q.found.push_back(std::move(e));}
    }
    return q;
}
inline void process(State& state,const std::vector<Event>& events,const std::vector<Entry>& entries,const std::vector<std::string>& history,std::size_t output_size,int visible_lines,const std::function<void(const std::string&)>& submit,const std::function<std::string()>& clipboard,const std::function<void()>& clear_all){
    for(const auto& e:events){
        if(e.kind==Event::Character){if(e.value<=127)state.insert(std::string(1,static_cast<char>(e.value)));continue;}
        if(e.kind==Event::Wheel||e.value==0x21||e.value==0x22){const bool up=e.kind==Event::Wheel?e.value==1:e.value==0x21;const auto max=output_size>static_cast<std::size_t>(std::max(0,visible_lines))?output_size-static_cast<std::size_t>(visible_lines):0;if(up){if(state.output_offset)--state.output_offset;}else state.output_offset=std::min(max,state.output_offset+1);continue;}
        if(e.control&&(e.value=='C'||e.value=='V')){if(e.value=='C'){state.clear();state.output_offset=0;state.previous_output_size=0;clear_all();}else state.insert(clipboard());continue;}
        switch(e.value){
        case 0x0D:if(state.input.find_first_not_of(" \t")!=std::string::npos)submit(state.input);state.clear();break;
        case 0x08:if(state.cursor){state.input.erase(--state.cursor,1);state.invalidate();}break;
        case 0x2E:if(state.cursor<state.input.size()){state.input.erase(state.cursor,1);state.invalidate();}break;
        case 0x25:if(state.cursor)--state.cursor;break;
        case 0x27:if(state.cursor<state.input.size())++state.cursor;break;
        case 0x24:state.cursor=0;break;
        case 0x23:state.cursor=state.input.size();break;
        case 0x26:case 0x28:{if(e.value==0x26){if(state.history+1<static_cast<int>(history.size()))++state.history;}else if(state.history>=0)--state.history;state.input=state.history>=0?history[history.size()-1-static_cast<std::size_t>(state.history)]:std::string{};if(state.input.size()>input_limit)state.input.resize(input_limit);state.cursor=state.input.size();state.invalidate();break;}
        case 0x09:{if(state.completion_matches.empty()){const auto q=query(state.input,entries);state.completion_base=state.input;state.completion_start=q.start;state.completion_matches=q.found;state.selected=e.shift?0:-1;}
            if(!state.completion_matches.empty()){const int count=static_cast<int>(state.completion_matches.size());state.selected=(state.selected+(e.shift?-1:1)+count)%count;const auto& name=state.completion_matches[static_cast<std::size_t>(state.selected)].name;state.input=state.completion_base.substr(0,state.completion_start)+name+(count==1?" ":"");if(state.input.size()>input_limit)state.input.resize(input_limit);state.cursor=state.input.size();}break;}
        default:break;
        }
    }
}
inline std::vector<Draw> paint(State& state,float width,float height,float font_height,bool output_visible,const Colors& colors,const std::deque<std::string>& output,const std::vector<Entry>& entries,const std::function<float(std::string_view)>& measure){
    std::vector<Draw> result;if(width<32||height<32||font_height<=0)return result;
    const float minx=6,miny=6,maxx=width-6,maxy=height-6;
    const auto rect=[&](float x,float y,float w,float h,Color color){if(w>0&&h>0)result.push_back({Draw::Rectangle,x,y,w,h,color,{},-1});};
    const auto box=[&](float x,float y,float w,float h,Color color){Color dark=color;for(int i=0;i<3;++i)dark[i]*=.5f;rect(x,y,w,h,color);rect(x,y,2,h,dark);rect(x+w-2,y,2,h,dark);rect(x,y,w,2,dark);rect(x,y+h-2,w,2,dark);};
    const auto text=[&](float x,float baseline,std::string value,Color color){result.push_back({Draw::Text,x,baseline,0,0,color,std::move(value),-1});};
    const int visible=std::max(0,static_cast<int>((maxy-miny-font_height*2)-24)/static_cast<int>(font_height));
    const auto max_offset=output.size()>static_cast<std::size_t>(visible)?output.size()-static_cast<std::size_t>(visible):0;
    const auto old_max=state.previous_output_size>static_cast<std::size_t>(visible)?state.previous_output_size-static_cast<std::size_t>(visible):0;
    if(state.output_offset>=old_max)state.output_offset=max_offset;
    state.output_offset=std::min(state.output_offset,max_offset);state.previous_output_size=output.size();
    if(output_visible){
        box(minx,miny+32,maxx-minx,maxy-miny-32,colors[10]);const float x=minx+6,y=miny+38,w=maxx-minx-12,h=maxy-miny-44;
        text(x,(h-16+y)+font_height,title,colors[1]);
        const float barx=x+w-10;box(barx,y,10,h,colors[11]);float slider=h,slider_y=y;
        if(output.size()>static_cast<std::size_t>(visible)&&visible>0){slider*=static_cast<float>(visible)/static_cast<float>(output.size());slider_y+=(h-slider)*static_cast<float>(state.output_offset)/static_cast<float>(output.size()-static_cast<std::size_t>(visible));}
        box(barx,slider_y,10,slider,colors[12]);const float pad=output.size()<static_cast<std::size_t>(visible)?font_height*static_cast<float>(visible-static_cast<int>(output.size())):0;
        for(int line=0;line<visible;++line){const auto index=state.output_offset+static_cast<std::size_t>(line);if(index>=output.size())break;text(x,y+font_height*static_cast<float>(line+1)+pad,output[index],colors[13]);}
    }
    const float y=miny+6;float x=minx+6;box(x-6,y-6,maxx-minx,font_height+12,colors[0]);text(x,y+font_height,title,colors[1]);x+=measure(title)+6;text(x,y+font_height,">",colors[2]);x+=measure(">")+6;
    result.push_back({Draw::Cursor,x,y+font_height,0,0,colors[2],state.input,static_cast<int>(state.cursor)});
    if(state.input.empty())return result;
    // Searching thousands of dvars every frame is wasteful: redo it only on a change.
    static Query cached;static std::string cached_key;static const Entry* cached_entries=nullptr;
    const bool completing=!state.completion_matches.empty();const auto key=(completing?"T":"I")+(completing?state.completion_base:state.input);
    if(key!=cached_key||entries.data()!=cached_entries){cached=query(key.substr(1),entries);if(completing)cached.found=state.completion_matches;cached_key=key;cached_entries=entries.data();}
    const Query& q=cached;const int selected=completing?state.selected:-1;
    if(state.cursor==state.input.size()&&!q.found.empty()){
        const auto& candidate=q.found[static_cast<std::size_t>(selected>=0?selected:0)].name;
        const auto current=state.input.substr(std::min(q.start,state.input.size()));
        if(candidate.size()>current.size()&&lower(candidate).compare(0,current.size(),lower(current))==0)text(x+measure(state.input),y+font_height,candidate.substr(current.size()),colors[14]);
    }
    const auto hint_box=[&](int lines,float offset){const float h=lines*font_height+12;box(x-6,y-3+font_height+12+offset,maxx-(x-6),h,colors[3]);return h;};
    const auto hint=[&](int line,std::string value,Color color,float horizontal,float offset){text(x+horizontal,font_height+y+font_height*(line+1)+15+offset,std::move(value),color);};
    float offset=0;
    if(q.has_details){const auto column=std::floor((maxx-x)/4);const auto h=hint_box(3,0);hint(0,q.details.name,colors[7],0,0);hint(0,current_text(q.details),colors[8],column,0);hint(1,"  default",colors[9],0,0);hint(1,default_text(q.details),colors[9],column,0);hint(2,q.details.description,colors[4],0,0);offset=h+3;
        std::vector<std::string> domain;std::istringstream in(q.details.domain);std::string line;while(std::getline(in,line))domain.push_back(line);if(domain.empty())domain.push_back("Domain is unavailable");const auto dh=hint_box(static_cast<int>(domain.size()),offset);for(std::size_t i=0;i<domain.size();++i)hint(static_cast<int>(i),domain[i],colors[6],0,offset);offset+=dh+3;
        if(!q.argument||q.found.size()<=2||!q.details.arguments.empty())return result;
    }
    if(q.found.empty()){
        if(q.argument)for(const auto& item:entries)if(item.command&&lower(item.name)==lower(q.command)){hint_box(1,0);hint(0,item.name,colors[6],0,0);break;}
        return result;
    }
    const auto count=std::min(q.found.size(),hint_limit),hidden=q.found.size()-count;hint_box(static_cast<int>(count+(hidden?1:0)),offset);
    const std::size_t first=selected>=static_cast<int>(count)?static_cast<std::size_t>(selected)-count+1:0;
    for(std::size_t i=0;i<count;++i){const auto& item=q.found[first+i];const bool chosen=selected==static_cast<int>(first+i);if(chosen)rect(x-2,y+font_height*(static_cast<float>(i)+1)+18+offset,maxx-x-2,font_height,highlight);
        hint(static_cast<int>(i),item.name,chosen?colors[15]:item.command?colors[6]:colors[7],0,offset);
        const auto column=std::floor((maxx-x)/4);if(!item.command){
            const std::string value=item.available?item.current==item.reset?quoted(item.current):quoted(item.current)+"  (default "+quoted(item.reset)+")":default_text(item);const auto last=std::floor((maxx-x)/1.7f);
            hint(static_cast<int>(i),value,item.available?colors[8]:colors[9],column,offset);if(!item.description.empty()&&column+measure(value)+12<last)hint(static_cast<int>(i),item.description,colors[9],last,offset);}else if(!item.description.empty())hint(static_cast<int>(i),item.description,colors[9],column,offset);
    }
    if(hidden)hint(static_cast<int>(count),"... "+std::to_string(hidden)+" more (tab to cycle)",colors[9],0,offset);
    return result;
}
}
