#pragma once
// Diagnostics only: records why the game stopped. Changes no game behaviour.
namespace crashlog
{
    void install();       // vectored handler + exit hooks (data only, call after unpack)
    void move_to_front(); // the game adds its own handlers; stay ahead of them
    void hook_com_error();
}
