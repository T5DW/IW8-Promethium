#pragma once
#include <cstdint>
#include "console_hotkeys.hpp"
#include <unordered_set>
#include <vector>
#include <cstddef>
namespace overlay {
// Protected by the renderer's routing mutex. Only a final PRESENT transition
// of one of this swapchain's buffers can identify its native command queue.
class BackbufferRouting {
    std::unordered_set<std::uintptr_t> buffers,final_lists;
public:
    void publish(const std::vector<std::uintptr_t>& values){buffers={values.begin(),values.end()};final_lists.clear();}
    void reset(std::uintptr_t list){final_lists.erase(list);}
    void barrier(std::uintptr_t list,std::uintptr_t resource,bool final_present){
        if(final_present&&buffers.count(resource)){if(final_lists.size()>=4096)final_lists.clear();final_lists.insert(list);}
    }
    template<class Lists> bool submitted(const Lists& lists){bool found=false;for(const auto list:lists)found=final_lists.erase(static_cast<std::uintptr_t>(list))!=0||found;return found;}
};
class FrameFlight {
    std::uint64_t draws=0;
public:
    std::size_t next(std::size_t count)const{return count?static_cast<std::size_t>(draws%count):0;}
    void submitted(){++draws;}
    void reset(){draws=0;}
};

}
