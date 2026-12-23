#include "overlay.hpp"
#include "model.hpp"
#include "reference_console.hpp"
#include "ui.hpp"
#include "preferences.hpp"
#include "imgui.h"

namespace overlay {
namespace {
reference::State editor;
}
void draw_ui(){
    auto& m=model();auto& io=ImGui::GetIO();
    const auto generation=m.reset_input.load();
    if(generation!=editor.reset_seen){editor.clear();editor.reset_seen=generation;}
    Colors colors;std::shared_ptr<const Entries> list_;std::vector<std::string> history;std::deque<std::string> output;
    {const std::lock_guard<std::mutex> lock(m.mutex);colors=m.colors;list_=m.entries;history=m.history;output=m.output;}
    const Entries& entries=*list_;
    const float font_height=ImGui::GetFontSize();
    const int lines=std::max(0,static_cast<int>((io.DisplaySize.y-font_height*2-36)/font_height));
    std::vector<reference::Event> events;
    for(int i=0;i<io.InputQueueCharacters.Size;++i){const auto c=io.InputQueueCharacters[i];if(c>=32&&c<127&&!io.KeyCtrl&&!io.KeyAlt)events.push_back({reference::Event::Character,static_cast<unsigned>(c)});}
    const bool output_chord=io.KeyCtrl&&io.KeyShift&&ImGui::IsKeyPressed(ImGuiKey_Tab,false);
    if(output_chord)preferences::toggle_output();
    const std::pair<ImGuiKey,unsigned> keys[]={
        {ImGuiKey_Enter,0x0D},{ImGuiKey_KeypadEnter,0x0D},{ImGuiKey_Backspace,0x08},
        {ImGuiKey_Delete,0x2E},{ImGuiKey_LeftArrow,0x25},{ImGuiKey_RightArrow,0x27},
        {ImGuiKey_Home,0x24},{ImGuiKey_End,0x23},{ImGuiKey_UpArrow,0x26},{ImGuiKey_DownArrow,0x28},
        {ImGuiKey_Tab,0x09},{ImGuiKey_PageUp,0x21},{ImGuiKey_PageDown,0x22}};
    for(const auto& key:keys)if(!(output_chord&&key.first==ImGuiKey_Tab)&&ImGui::IsKeyPressed(key.first))events.push_back({reference::Event::Key,key.second,io.KeyCtrl,io.KeyShift});
    if(io.KeyCtrl)for(const auto& key:{std::pair<ImGuiKey,unsigned>{ImGuiKey_C,'C'},{ImGuiKey_V,'V'}})if(ImGui::IsKeyPressed(key.first,false))events.push_back({reference::Event::Key,key.second,true,io.KeyShift});
    if(io.MouseWheel!=0)for(int i=0;i<std::min(20,std::max(1,static_cast<int>(std::fabs(io.MouseWheel)*3)));++i)events.push_back({reference::Event::Wheel,io.MouseWheel>0?1u:0u});
    reference::process(editor,events,entries,history,output.size(),lines,
        [](const std::string& text){submit(text);},
        []{const auto* text=ImGui::GetClipboardText();return text?std::string(text):std::string{};},
        [&]{const std::lock_guard<std::mutex> lock(m.mutex);m.output.clear();m.history.clear();});
    const auto measure=[](std::string_view value){return ImGui::CalcTextSize(value.data(),value.data()+value.size(),false).x;};
    const auto draws=reference::paint(editor,io.DisplaySize.x,io.DisplaySize.y,font_height,m.output_visible.load(),colors,output,entries,measure);
    auto* list=ImGui::GetBackgroundDrawList();
    list->PushClipRect({0,0},io.DisplaySize,true);
    for(const auto& draw:draws){
        const auto color=ImGui::ColorConvertFloat4ToU32({draw.color[0],draw.color[1],draw.color[2],draw.color[3]});
        if(draw.kind==reference::Draw::Rectangle)list->AddRectFilled({draw.x,draw.y},{draw.x+draw.w,draw.y+draw.h},color);
        else {
            // Dark blue on dark grey needs a light edge to stay readable.
            if(draw.kind==reference::Draw::Text&&draw.color==colors[1]&&draw.text==reference::title)
                for(const auto& o:{ImVec2{-1,0},ImVec2{1,0},ImVec2{0,-1},ImVec2{0,1}})list->AddText({draw.x+o.x,draw.y-font_height+o.y},IM_COL32(150,175,255,48),draw.text.c_str());
            list->AddText({draw.x,draw.y-font_height},color,draw.text.c_str());
            if(draw.kind==reference::Draw::Cursor&&draw.cursor>=0&&std::fmod(ImGui::GetTime(),1.0)<.6){
                const auto cursor=std::min(draw.text.size(),static_cast<std::size_t>(draw.cursor));
                const float x=draw.x+measure(std::string_view(draw.text).substr(0,cursor));
                list->AddText({x,draw.y-font_height},color,"|");
            }
        }
    }
    list->PopClipRect();
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    ImGui::SetNextFrameWantCaptureMouse(true);
}
}
