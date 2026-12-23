#pragma once
#include <windows.h>

namespace launcher_view {
// The sidebar: Home, the shared standard's settings tabs that have settings here (recomp-launcher's docs/SETTINGS.md),
// then Build & updates. A page's command is Home + its place. Cheats is a page opened from Gameplay, not in the sidebar.
enum class Page { Home, Gameplay, Controls, Display, Graphics, Interface, Build, Cheats, All };
enum Command { Home = 210, Gameplay, Controls, Display, Graphics, Interface, Build, Cheats };

RECT initial_bounds(DWORD style);
void enable_dpi();
int window_dpi(HWND window);
void initialize(HWND window);
void destroy();
void layout();
void change_page(Page page);
Page current_page();
void set_install_state(bool installed, bool current, bool standalone, bool portable);
void theme_changed();

HWND button(Page page, const wchar_t* title, int id, int x, int y, int w, int h);
HWND label(Page page, const wchar_t* title, int x, int y, int w, int h);
HWND field(Page page, const wchar_t* title, int id, int y);
HWND checkbox(Page page, const wchar_t* title, int id, int x, int y, int w);
void paint(HDC supplied = nullptr);
bool draw_item(const DRAWITEMSTRUCT& item);
LRESULT colors(HDC dc, HWND control);
} // namespace launcher_view
