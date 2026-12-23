#include "version.hpp"
#include "common.hpp"
#include "../log.hpp"
#include "overlay.hpp"
#include "ui.hpp"
#include "model.hpp"
#include "preferences.hpp"
#include "input_capture.hpp"
#include "render_lifecycle.hpp"
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx12.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <MinHook.h>
#include <deque>
#include <filesystem>
using Microsoft::WRL::ComPtr;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace overlay {
namespace {
std::atomic<bool> visible{false},stopping{false},render_disabled{false};
std::recursive_mutex graphics_mutex;std::mutex queue_mutex,input_mutex,key_mutex;
BackbufferRouting routing;ComPtr<ID3D12CommandQueue> routed_queue,last_direct;
// Tracking every barrier costs a lock on the game's hottest calls, so it stops as soon
// as the presenting queue is known. If it isn't found in 300 frames, use the last
// direct queue the game submitted to.
std::atomic<bool> tracking{false};int unrouted=0;
thread_local bool overlay_work=false;
struct OverlayWork {bool previous=overlay_work;OverlayWork(){overlay_work=true;}~OverlayWork(){overlay_work=previous;}};
struct Message {HWND window;UINT message;WPARAM w;LPARAM l;};std::deque<Message> messages;
const UINT release_message=RegisterWindowMessageW(L"IW8Promethium.Console.ReleaseInput");
// Asks the window's own thread to change the title; doing it from the render thread could deadlock.
const UINT title_message=RegisterWindowMessageW(L"IW8Promethium.SetTitle");
constexpr const wchar_t* window_title=L"" CLIENT_TITLE;
WNDPROC previous_proc=nullptr;HWND hooked_window=nullptr;HWND selected_window=nullptr;
using Present=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
using Present1=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*,UINT,UINT,const DXGI_PRESENT_PARAMETERS*);
using Resize=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT,UINT,DXGI_FORMAT,UINT);
using Resize1=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*,UINT,UINT,UINT,DXGI_FORMAT,UINT,const UINT*,IUnknown*const*);
using Barriers=void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*,UINT,const D3D12_RESOURCE_BARRIER*);
using ResetList=HRESULT(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*,ID3D12CommandAllocator*,ID3D12PipelineState*);
Barriers original_barriers=nullptr;ResetList original_reset_list=nullptr;
using Execute=void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*,UINT,ID3D12CommandList*const*);
Present original_present=nullptr;Present1 original_present1=nullptr;Resize original_resize=nullptr;Resize1 original_resize1=nullptr;Execute original_execute=nullptr;
std::vector<void*> hooks;
RECT previous_clip{};bool clip_saved=false;
bool raw_keyboard=false,raw_mouse=false;ToggleKeys toggle_keys;POINT virtual_mouse{};
void check_raw_modes(){UINT count=0;GetRegisteredRawInputDevices(nullptr,&count,sizeof(RAWINPUTDEVICE));std::vector<RAWINPUTDEVICE> devices(count);if(count&&GetRegisteredRawInputDevices(devices.data(),&count,sizeof(RAWINPUTDEVICE))!=UINT(-1))for(const auto& d:devices)if(d.usUsagePage==1&&(d.dwFlags&RIDEV_NOLEGACY)==RIDEV_NOLEGACY){if(d.usUsage==6)raw_keyboard=true;if(d.usUsage==2)raw_mouse=true;}}
bool toggle_key(UINT key,bool down){const std::lock_guard<std::mutex> lock(key_mutex);bool change=false;const bool consume=toggle_keys.event(key,down,change);if(change){
    // Shift+` shows or hides the grey output panel, opening the console first if needed.
    if(GetAsyncKeyState(VK_SHIFT)&0x8000){if(visible)preferences::toggle_output();else{model().output_visible=true;toggle();}}else toggle();}return consume;}
void input_message(HWND window,UINT message,WPARAM w,LPARAM l){const std::lock_guard<std::mutex> lock(input_mutex);if(messages.size()<2048)messages.push_back({window,message,w,l});}

void checked(HRESULT result,const char* message){if(FAILED(result))throw std::runtime_error(message);}
LRESULT CALLBACK window_proc(HWND window,UINT message,WPARAM w,LPARAM l){
    const auto original=previous_proc;
    if(message==title_message){SetWindowTextW(window,window_title);return 0;}
    if(message==WM_SETTEXT)l=reinterpret_cast<LPARAM>(window_title); // the game can't put its own title back
    if(message==release_message){const UINT native=w<256?WM_KEYUP:static_cast<UINT>(w);return original?CallWindowProcW(original,window,native,w<256?w:0,l):0;}
    if((message==WM_KEYDOWN||message==WM_KEYUP||message==WM_SYSKEYDOWN||message==WM_SYSKEYUP)&&toggle_key(normalize_console_key(static_cast<UINT>(w),(static_cast<UINT_PTR>(l)>>16)&0xFF),message==WM_KEYDOWN||message==WM_SYSKEYDOWN))return 0;
    if(message==WM_INPUT){
        RAWINPUT data{};UINT bytes=sizeof(data);
        if(GetRawInputData(reinterpret_cast<HRAWINPUT>(l),RID_INPUT,&data,&bytes,sizeof(RAWINPUTHEADER))!=UINT(-1)){
            if(data.header.dwType==RIM_TYPEKEYBOARD){const auto& key=data.data.keyboard;const bool down=(key.Flags&RI_KEY_BREAK)==0;
                if(toggle_key(normalize_console_key(key.VKey,key.MakeCode),down))return DefWindowProcW(window,message,w,l);
                if(visible&&raw_keyboard){
                    if(key.VKey==VK_ESCAPE&&down){toggle();return DefWindowProcW(window,message,w,l);}
                    input_message(window,down?WM_KEYDOWN:WM_KEYUP,key.VKey,static_cast<LPARAM>(key.MakeCode)<<16);
                    if(down){BYTE state[256]{};GetKeyboardState(state);for(int vk:{VK_SHIFT,VK_CONTROL,VK_MENU})state[vk]=GetAsyncKeyState(vk)&0x8000?0x80:0;if(key.VKey<256)state[key.VKey]|=0x80;WCHAR characters[8]{};const auto count=ToUnicodeEx(key.VKey,key.MakeCode,state,characters,8,0,GetKeyboardLayout(0));for(int i=0;i<count&&i<8;++i)input_message(window,WM_CHAR,characters[i],0);}
                }
            }else if(data.header.dwType==RIM_TYPEMOUSE&&visible&&raw_mouse){const auto& mouse=data.data.mouse;RECT area{};GetClientRect(window,&area);
                if(mouse.usFlags&MOUSE_MOVE_ABSOLUTE){virtual_mouse.x=static_cast<LONG>((static_cast<long long>(mouse.lLastX)*area.right)/65535);virtual_mouse.y=static_cast<LONG>((static_cast<long long>(mouse.lLastY)*area.bottom)/65535);}
                else{virtual_mouse.x+=mouse.lLastX;virtual_mouse.y+=mouse.lLastY;}
                virtual_mouse.x=std::clamp<LONG>(virtual_mouse.x,0,std::max<LONG>(0,area.right-1));virtual_mouse.y=std::clamp<LONG>(virtual_mouse.y,0,std::max<LONG>(0,area.bottom-1));
                input_message(window,WM_MOUSEMOVE,0,MAKELPARAM(virtual_mouse.x,virtual_mouse.y));
                for(const auto pair:{std::pair<USHORT,UINT>{RI_MOUSE_LEFT_BUTTON_DOWN,WM_LBUTTONDOWN},{RI_MOUSE_LEFT_BUTTON_UP,WM_LBUTTONUP},{RI_MOUSE_RIGHT_BUTTON_DOWN,WM_RBUTTONDOWN},{RI_MOUSE_RIGHT_BUTTON_UP,WM_RBUTTONUP},{RI_MOUSE_MIDDLE_BUTTON_DOWN,WM_MBUTTONDOWN},{RI_MOUSE_MIDDLE_BUTTON_UP,WM_MBUTTONUP}})if(mouse.usButtonFlags&pair.first)input_message(window,pair.second,0,MAKELPARAM(virtual_mouse.x,virtual_mouse.y));
                if(mouse.usButtonFlags&RI_MOUSE_WHEEL)input_message(window,WM_MOUSEWHEEL,static_cast<WPARAM>(mouse.usButtonData)<<16,0);
            }
        }
        if(visible)return DefWindowProcW(window,message,w,l);
    }
    if(message==WM_KEYDOWN && w==VK_ESCAPE && visible){toggle();return 0;}
    if(message==WM_KILLFOCUS){{const std::lock_guard<std::mutex> lock(key_mutex);toggle_keys.reset();}if(visible)toggle();ClipCursor(nullptr);}
    const bool keyboard=(message>=WM_KEYFIRST&&message<=WM_KEYLAST);
    const bool mouse=(message>=WM_MOUSEFIRST&&message<=WM_MOUSELAST);
    if((visible || message==WM_KILLFOCUS) && (keyboard||mouse||message==WM_KILLFOCUS||message==WM_SETCURSOR)){
        if(message!=WM_KILLFOCUS && !(message==WM_CHAR&&(w=='`'||w=='~'))){const std::lock_guard<std::mutex> lock(input_mutex);if(messages.size()<2048)messages.push_back({window,message,w,l});}
        if(message!=WM_KILLFOCUS)return message==WM_SETCURSOR?TRUE:0;
    }
    if(visible && message==WM_INPUT)return DefWindowProcW(window,message,w,l);
    return original?CallWindowProcW(original,window,message,w,l):DefWindowProcW(window,message,w,l);
}
struct Frame {ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12Resource> buffer;D3D12_CPU_DESCRIPTOR_HANDLE rtv{};UINT64 fence=0;};
struct Graphics {
    IDXGISwapChain* chain=nullptr;ComPtr<IDXGISwapChain3> swap;ComPtr<ID3D12Device> device;ComPtr<ID3D12CommandQueue> queue,upload_queue;ComPtr<ID3D12GraphicsCommandList> list;ComPtr<ID3D12DescriptorHeap> rtv_heap,srv_heap;ComPtr<ID3D12Fence> fence;
    std::vector<Frame> frames;FrameFlight flight;UINT64 serial=0;HANDLE event=nullptr;ImGuiContext* context=nullptr;bool win32_ready=false,dx12_ready=false,last_visible=false;
    void load_font(){
        auto& io=ImGui::GetIO();ImFontConfig font;font.SizePixels=18;std::error_code ec;
        const auto custom=preferences::font();
        if(!custom.empty()&&io.Fonts->AddFontFromFileTTF(custom.string().c_str(),18))return;
        wchar_t windows[MAX_PATH]{};const auto size=GetWindowsDirectoryW(windows,MAX_PATH);
        const auto arial=size&&size<MAX_PATH?std::filesystem::path(windows)/"Fonts"/"arial.ttf":std::filesystem::path{};
        if(!arial.empty()&&std::filesystem::is_regular_file(arial,ec)&&io.Fonts->AddFontFromFileTTF(arial.string().c_str(),18))return;
        io.Fonts->AddFontDefault(&font);
    }
    bool wait(UINT64 value,DWORD timeout){if(!value||fence->GetCompletedValue()>=value)return true;if(FAILED(fence->SetEventOnCompletion(value,event)))return false;return WaitForSingleObject(event,timeout)==WAIT_OBJECT_0;}
    bool cleanup(){
        if(queue&&fence&&device&&SUCCEEDED(device->GetDeviceRemovedReason())){if(FAILED(queue->Signal(fence.Get(),++serial))||!wait(serial,1000))return false;}
        if(upload_queue&&fence&&device&&SUCCEEDED(device->GetDeviceRemovedReason())){if(FAILED(upload_queue->Signal(fence.Get(),++serial))||!wait(serial,1000))return false;}
        if(hooked_window&&previous_proc){SetWindowLongPtrW(hooked_window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(previous_proc));hooked_window=nullptr;}
        if(context){ImGui::SetCurrentContext(context);if(dx12_ready)ImGui_ImplDX12_Shutdown();if(win32_ready)ImGui_ImplWin32_Shutdown();ImGui::DestroyContext(context);context=nullptr;}
        dx12_ready=win32_ready=false;{const std::lock_guard<std::mutex> lock(queue_mutex);tracking=false;routing.publish({});routed_queue.Reset();last_direct.Reset();}frames.clear();flight.reset();list.Reset();rtv_heap.Reset();srv_heap.Reset();swap.Reset();queue.Reset();upload_queue.Reset();device.Reset();fence.Reset();if(event){CloseHandle(event);event=nullptr;}chain=nullptr;return true;
    }
    void init(IDXGISwapChain* candidate){
        if(chain==candidate&&context&&win32_ready)return;
        if(chain&&!cleanup())throw std::runtime_error("Overlay GPU fence did not complete during swapchain change");
        checked(candidate->QueryInterface(IID_PPV_ARGS(&swap)),"Overlay requires a DXGI swapchain3");
        checked(candidate->GetDevice(IID_PPV_ARGS(&device)),"Swapchain is not DirectX 12");
        DXGI_SWAP_CHAIN_DESC desc{};checked(candidate->GetDesc(&desc),"Could not inspect swapchain");if(!desc.OutputWindow||desc.BufferCount<2||desc.BufferCount>16)throw std::runtime_error("Unsupported overlay swapchain");
        chain=candidate;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;heap.NumDescriptors=desc.BufferCount;checked(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&rtv_heap)),"Could not allocate overlay RTV heap");
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=1;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;checked(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&srv_heap)),"Could not allocate overlay font heap");
        frames.resize(desc.BufferCount);const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);auto handle=rtv_heap->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<desc.BufferCount;++i){auto& frame=frames[i];checked(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&frame.allocator)),"Could not allocate overlay commands");checked(candidate->GetBuffer(i,IID_PPV_ARGS(&frame.buffer)),"Could not access swapchain buffer");frame.rtv=handle;device->CreateRenderTargetView(frame.buffer.Get(),nullptr,handle);handle.ptr+=step;}
        checked(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"Could not create overlay fence");event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("Could not create overlay fence event");
        context=ImGui::CreateContext();ImGui::SetCurrentContext(context);auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.ConfigWindowsMoveFromTitleBarOnly=true;load_font();ImGui::StyleColorsDark();auto& style=ImGui::GetStyle();style.WindowRounding=0;style.FrameRounding=0;style.ScrollbarRounding=0;
        if(!ImGui_ImplWin32_Init(desc.OutputWindow))throw std::runtime_error("Could not initialize ImGui Win32");win32_ready=true;
        check_raw_modes();virtual_mouse={static_cast<LONG>(desc.BufferDesc.Width/2),static_cast<LONG>(desc.BufferDesc.Height/2)};
        hooked_window=desc.OutputWindow;SetLastError(0);previous_proc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hooked_window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&window_proc)));if(!previous_proc&&GetLastError())throw std::runtime_error("Could not install overlay input handler");PostMessageW(hooked_window,title_message,0,0);
        {const std::lock_guard<std::mutex> lock(queue_mutex);std::vector<std::uintptr_t> buffers;for(const auto& frame:frames)buffers.push_back(reinterpret_cast<std::uintptr_t>(frame.buffer.Get()));routing.publish(buffers);routed_queue.Reset();unrouted=0;tracking=true;}
        LOG("ImGui console input ready: press `; waiting for the backbuffer queue");
    }
    bool prepare_renderer(){
        ComPtr<ID3D12CommandQueue> selected;{const std::lock_guard<std::mutex> lock(queue_mutex);if(!routed_queue&&last_direct&&++unrouted>=300){routed_queue=last_direct;tracking=false;LOG("Console: using the last direct queue");}selected=routed_queue;}
        if(!selected)return false;
        ComPtr<ID3D12Device> owner;checked(selected->GetDevice(IID_PPV_ARGS(&owner)),"Could not inspect native presentation queue");
        if(owner.Get()!=device.Get()||selected->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)return false;
        if(dx12_ready&&queue.Get()==selected.Get())return true;
        if(queue&&fence){checked(queue->Signal(fence.Get(),++serial),"Old presentation queue fence failed");if(!wait(serial,1000))throw std::runtime_error("Previous overlay GPU work is still pending");}
        if(dx12_ready){ImGui_ImplDX12_Shutdown();dx12_ready=false;}
        list.Reset();queue=selected;flight.reset();
        if(!upload_queue){D3D12_COMMAND_QUEUE_DESC upload_desc{};upload_desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;upload_desc.NodeMask=queue->GetDesc().NodeMask;checked(device->CreateCommandQueue(&upload_desc,IID_PPV_ARGS(&upload_queue)),"Could not create isolated font upload queue");}
        checked(device->CreateCommandList(queue->GetDesc().NodeMask,D3D12_COMMAND_LIST_TYPE_DIRECT,frames[0].allocator.Get(),nullptr,IID_PPV_ARGS(&list)),"Could not create overlay list for native queue");
        checked(list->Close(),"Could not close overlay list");
        DXGI_SWAP_CHAIN_DESC desc{};checked(chain->GetDesc(&desc),"Could not inspect presentation format");
        ImGui_ImplDX12_InitInfo info{};info.Device=device.Get();info.CommandQueue=upload_queue.Get();info.NumFramesInFlight=static_cast<int>(desc.BufferCount);info.RTVFormat=desc.BufferDesc.Format;info.SrvDescriptorHeap=srv_heap.Get();info.UserData=this;
        info.SrvDescriptorAllocFn=[](ImGui_ImplDX12_InitInfo* i,D3D12_CPU_DESCRIPTOR_HANDLE* cpu,D3D12_GPU_DESCRIPTOR_HANDLE* gpu){*cpu=i->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();*gpu=i->SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();};info.SrvDescriptorFreeFn=[](ImGui_ImplDX12_InitInfo*,D3D12_CPU_DESCRIPTOR_HANDLE,D3D12_GPU_DESCRIPTOR_HANDLE){};
        if(!ImGui_ImplDX12_Init(&info))throw std::runtime_error("Could not initialize ImGui DX12");dx12_ready=true;

        LOG("ImGui backend: creating checked shaders/font texture; native backbuffer queue identified");
        if(!ImGui_ImplDX12_CreateDeviceObjects())throw std::runtime_error("ImGui shaders/root signature/pipeline creation failed; overlay was not submitted");
        LOG("ImGui backend ready: shaders, font texture and descriptors created");
        return true;
    }
    void render(IDXGISwapChain* candidate){
        OverlayWork own_work;init(candidate);ImGui::SetCurrentContext(context);
        if(!prepare_renderer())return;
        const bool now_visible=visible.load();if(now_visible!=last_visible){ImGui::GetIO().ClearInputKeys();ImGui::GetIO().ClearInputCharacters();ImGui::GetIO().AddFocusEvent(GetForegroundWindow()==hooked_window);last_visible=now_visible;}
        if(!now_visible)return;
        const auto index=swap->GetCurrentBackBufferIndex();if(index>=frames.size())return;
        auto& target=frames[index];auto& frame=frames[flight.next(frames.size())];
        if(!wait(frame.fence,100))return;
        ImGui_ImplDX12_NewFrame();ImGui_ImplWin32_NewFrame();
        std::deque<Message> input;{const std::lock_guard<std::mutex> lock(input_mutex);input.swap(messages);}for(const auto& msg:input)ImGui_ImplWin32_WndProcHandler(msg.window,msg.message,msg.w,msg.l);
        ImGui::GetIO().MouseDrawCursor=true;
        ImGui::NewFrame();draw_ui();ImGui::Render();
        checked(frame.allocator->Reset(),"Overlay allocator reset failed");checked(list->Reset(frame.allocator.Get(),nullptr),"Overlay list reset failed");
        D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;barrier.Transition.pResource=target.buffer.Get();barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;list->ResourceBarrier(1,&barrier);list->OMSetRenderTargets(1,&target.rtv,FALSE,nullptr);ID3D12DescriptorHeap* heaps[]={srv_heap.Get()};list->SetDescriptorHeaps(1,heaps);ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(),list.Get());std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);list->ResourceBarrier(1,&barrier);checked(list->Close(),"Overlay command close failed");
        // Submit after the game's final PRESENT transition, on that same
        // DIRECT queue. No waits are inserted into unrelated game queues.
        ID3D12CommandList* lists[]={list.Get()};original_execute(queue.Get(),1,lists);
        checked(queue->Signal(fence.Get(),++serial),"Presentation queue fence failed");frame.fence=serial;flight.submitted();
        static bool first_draw=false;if(!first_draw){first_draw=true;LOG("ImGui DX12: first console frame submitted");}

    }
} graphics;
void STDMETHODCALLTYPE execute_hook(ID3D12CommandQueue* queue,UINT count,ID3D12CommandList*const* lists){
    original_execute(queue,count,lists);
    if(tracking&&!overlay_work&&!stopping&&queue->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_DIRECT){
        std::vector<std::uintptr_t> commands;commands.reserve(count);for(UINT i=0;lists&&i<count;++i)commands.push_back(reinterpret_cast<std::uintptr_t>(lists[i]));
        const std::lock_guard<std::mutex> lock(queue_mutex);if(!tracking)return;last_direct=queue;if(routing.submitted(commands)){routed_queue=queue;tracking=false;}
    }
}
void STDMETHODCALLTYPE barriers_hook(ID3D12GraphicsCommandList* list,UINT count,const D3D12_RESOURCE_BARRIER* barriers){
    original_barriers(list,count,barriers);
    if(!tracking||overlay_work||stopping||!barriers)return;
    const std::lock_guard<std::mutex> lock(queue_mutex);
    for(UINT i=0;i<count;++i){const auto& b=barriers[i];if(b.Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && !(b.Flags&D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY))routing.barrier(reinterpret_cast<std::uintptr_t>(list),reinterpret_cast<std::uintptr_t>(b.Transition.pResource),b.Transition.StateAfter==D3D12_RESOURCE_STATE_PRESENT);}
}
HRESULT STDMETHODCALLTYPE reset_list_hook(ID3D12GraphicsCommandList* list,ID3D12CommandAllocator* allocator,ID3D12PipelineState* pipeline){
    const auto result=original_reset_list(list,allocator,pipeline);if(tracking&&SUCCEEDED(result)){const std::lock_guard<std::mutex> lock(queue_mutex);routing.reset(reinterpret_cast<std::uintptr_t>(list));}return result;
}
thread_local bool in_present=false;
void before_present(IDXGISwapChain* chain){if(stopping||render_disabled)return;const std::lock_guard<std::recursive_mutex> lock(graphics_mutex);
    DXGI_SWAP_CHAIN_DESC description{};if(FAILED(chain->GetDesc(&description))||!description.OutputWindow||!IsWindowVisible(description.OutputWindow))return;
    RECT rectangle{};if(!GetClientRect(description.OutputWindow,&rectangle)||rectangle.right-rectangle.left<320||rectangle.bottom-rectangle.top<200)return;
    if(selected_window&&selected_window!=description.OutputWindow&&IsWindow(selected_window))return;
    selected_window=description.OutputWindow;
    static bool first_present=false;if(!first_present){first_present=true;LOG("ImGui DX12: game Present callback active");}
    ImGuiContext* previous=ImGui::GetCurrentContext();if(previous==graphics.context)previous=nullptr;
    struct RestoreContext {ImGuiContext* previous;~RestoreContext(){ImGui::SetCurrentContext(previous);}} restore{previous};
    try{graphics.render(chain);}catch(const std::exception& e){render_disabled=true;if(visible)toggle();con_log("ImGui overlay disabled: %s",e.what());graphics.cleanup();}}
HRESULT STDMETHODCALLTYPE present_hook(IDXGISwapChain* chain,UINT sync,UINT flags){if(in_present||(flags&DXGI_PRESENT_TEST))return original_present(chain,sync,flags);in_present=true;before_present(chain);const auto result=original_present(chain,sync,flags);in_present=false;return result;}
HRESULT STDMETHODCALLTYPE present1_hook(IDXGISwapChain1* chain,UINT sync,UINT flags,const DXGI_PRESENT_PARAMETERS* params){if(in_present||(flags&DXGI_PRESENT_TEST))return original_present1(chain,sync,flags,params);in_present=true;before_present(chain);const auto result=original_present1(chain,sync,flags,params);in_present=false;return result;}
bool before_resize(IDXGISwapChain* chain){const std::lock_guard<std::recursive_mutex> lock(graphics_mutex);return graphics.chain!=chain||graphics.cleanup();}
HRESULT STDMETHODCALLTYPE resize_hook(IDXGISwapChain* chain,UINT count,UINT w,UINT h,DXGI_FORMAT format,UINT flags){if(!before_resize(chain))return DXGI_ERROR_WAS_STILL_DRAWING;return original_resize(chain,count,w,h,format,flags);}
HRESULT STDMETHODCALLTYPE resize1_hook(IDXGISwapChain3* chain,UINT count,UINT w,UINT h,DXGI_FORMAT format,UINT flags,const UINT* masks,IUnknown*const* queues){if(!before_resize(chain))return DXGI_ERROR_WAS_STILL_DRAWING;return original_resize1(chain,count,w,h,format,flags,masks,queues);}
}
bool opened(){return visible.load();}
void toggle(){if(render_disabled&&!visible){con_log("ImGui overlay unavailable after renderer failure; see the preceding error");return;}const std::lock_guard<std::mutex> lock(input_mutex);const bool opening=!visible.load();visible=opening;messages.clear();++model().reset_input;model().refresh=true;if(opening){clip_saved=GetClipCursor(&previous_clip)!=FALSE;ClipCursor(nullptr);for(UINT key=8;key<256;++key)if(key!=VK_OEM_3&&(GetAsyncKeyState(static_cast<int>(key))&0x8000))PostMessageW(hooked_window,release_message,key,(static_cast<LPARAM>(MapVirtualKeyW(key,MAPVK_VK_TO_VSC))<<16)|(1LL<<30)|(1LL<<31));for(UINT message:{WM_LBUTTONUP,WM_RBUTTONUP,WM_MBUTTONUP})PostMessageW(hooked_window,release_message,message,0);}else if(clip_saved){if(GetForegroundWindow()==hooked_window)ClipCursor(&previous_clip);else ClipCursor(nullptr);clip_saved=false;}}
void install(){
    const std::lock_guard<std::recursive_mutex> lock(graphics_mutex);
    if(stopping)return;
    const auto foreground=GetAncestor(GetForegroundWindow(),GA_ROOT);DWORD pid=0;GetWindowThreadProcessId(foreground,&pid);
    if(pid==GetCurrentProcessId()&&foreground!=GetConsoleWindow()){
        const UINT layout_key=MapVirtualKeyExW(0x29,MAPVK_VSC_TO_VK_EX,GetKeyboardLayout(0));
        const bool grave=(GetAsyncKeyState(VK_OEM_3)&0x8000)||(layout_key&&layout_key<256&&(GetAsyncKeyState(static_cast<int>(layout_key))&0x8000));
        toggle_key(VK_OEM_3,grave);
    }
    if(!hooks.empty())return;
    static int attempts=0;static ULONGLONG next_try=0;
    if(attempts>=10||GetTickCount64()<next_try)return;
    ++attempts;next_try=GetTickCount64()+1000;
    if(attempts==1)preferences::load();
    const auto dxgi=LoadLibraryA("dxgi.dll"),d3d12=LoadLibraryA("d3d12.dll");
    const auto create_factory=dxgi?reinterpret_cast<HRESULT(WINAPI*)(REFIID,void**)>(reinterpret_cast<void*>(GetProcAddress(dxgi,"CreateDXGIFactory1"))):nullptr;
    const auto create_device=d3d12?reinterpret_cast<HRESULT(WINAPI*)(IUnknown*,D3D_FEATURE_LEVEL,REFIID,void**)>(reinterpret_cast<void*>(GetProcAddress(d3d12,"D3D12CreateDevice"))):nullptr;
    if(!create_factory||!create_device){con_log("Console: DirectX 12 is not available");attempts=10;return;}
    render_disabled=false;
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"IW8PromethiumProbe";const auto atom=RegisterClassW(&wc);if(!atom){con_log("Console: could not register the probe window");return;}
    HWND window=CreateWindowExW(0,wc.lpszClassName,L"",WS_OVERLAPPEDWINDOW,0,0,4,4,nullptr,nullptr,wc.hInstance,nullptr);
    try{
        if(!window)throw std::runtime_error("Could not create DXGI probe window");ComPtr<IDXGIFactory4> factory;ComPtr<ID3D12Device> device;ComPtr<ID3D12CommandQueue> queue;ComPtr<IDXGISwapChain1> chain;ComPtr<IDXGISwapChain3> chain3;ComPtr<ID3D12CommandAllocator> probe_allocator;ComPtr<ID3D12GraphicsCommandList> probe_list;
        checked(create_factory(IID_PPV_ARGS(&factory)),"Could not create DXGI factory");checked(create_device(nullptr,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"Could not create DX12 probe device");D3D12_COMMAND_QUEUE_DESC desc{};desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;checked(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)),"Could not create DX12 probe queue");
        DXGI_SWAP_CHAIN_DESC1 swap{};swap.Width=4;swap.Height=4;swap.Format=DXGI_FORMAT_R8G8B8A8_UNORM;swap.SampleDesc.Count=1;swap.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;swap.BufferCount=2;swap.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;checked(factory->CreateSwapChainForHwnd(queue.Get(),window,&swap,nullptr,nullptr,&chain),"Could not create DXGI probe swapchain");checked(chain.As(&chain3),"Could not access DXGI probe vtable");
        checked(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&probe_allocator)),"Could not create probe allocator");
        checked(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,probe_allocator.Get(),nullptr,IID_PPV_ARGS(&probe_list)),"Could not create probe command list");checked(probe_list->Close(),"Could not close probe list");
        const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)throw std::runtime_error(MH_StatusToString(status));
        auto** table=*reinterpret_cast<void***>(chain3.Get());auto** queue_table=*reinterpret_cast<void***>(queue.Get());auto** list_table=*reinterpret_cast<void***>(probe_list.Get());
        const auto add=[&](void* target,void* replacement,void** original){const auto result=MH_CreateHook(target,replacement,original);if(result!=MH_OK)throw std::runtime_error(MH_StatusToString(result));hooks.push_back(target);};
        add(table[8],reinterpret_cast<void*>(&present_hook),reinterpret_cast<void**>(&original_present));add(table[22],reinterpret_cast<void*>(&present1_hook),reinterpret_cast<void**>(&original_present1));add(table[13],reinterpret_cast<void*>(&resize_hook),reinterpret_cast<void**>(&original_resize));add(table[39],reinterpret_cast<void*>(&resize1_hook),reinterpret_cast<void**>(&original_resize1));add(queue_table[10],reinterpret_cast<void*>(&execute_hook),reinterpret_cast<void**>(&original_execute));
        add(list_table[26],reinterpret_cast<void*>(&barriers_hook),reinterpret_cast<void**>(&original_barriers));
        add(list_table[10],reinterpret_cast<void*>(&reset_list_hook),reinterpret_cast<void**>(&original_reset_list));
        install_input_capture(add);
        for(auto target:hooks)if(MH_EnableHook(target)!=MH_OK)throw std::runtime_error("Could not enable DXGI overlay hooks");
        HMODULE self=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&install),&self);
        LOG("ImGui DX12 console installed (starts hidden); press ` to open");
    }catch(const std::exception& e){const std::string message=e.what();const char* error=message.c_str();for(auto target:hooks){MH_DisableHook(target);MH_RemoveHook(target);}hooks.clear();if(window)DestroyWindow(window);UnregisterClassW(wc.lpszClassName,wc.hInstance);con_log("Console could not start: %s",error);return;}
    DestroyWindow(window);UnregisterClassW(wc.lpszClassName,wc.hInstance);
}
}
