# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.21)
set(host_files "^(preview\\.cpp|codex_preview\\.(cpp|hpp)|product/winhost/.*|[^/]+\\.(rc2?|dlg|rcinc))$")

# Scan source text, including inactive preprocessor branches. File pickers and
# top-level window creation remain available to the host.
function(ui_violations path code output)
    set(found)
    string(REPLACE "\\\n" "" code "${code}")
    string(TOLOWER "${code}" lower)
    if(path MATCHES "\\.(rc2?|dlg|rcinc)$")
        if(lower MATCHES "(^|[^a-z0-9_])(dialog(ex)?|menu(ex)?|dlginit|rt_dialog|rt_menu)([^a-z0-9_]|$)")
            list(APPEND found "dialog/menu resource")
        endif()
    endif()
    string(CONCAT native
        "MessageBox|TaskDialog|DialogBox|CreateDialog|EndDialog|GetDlgItem|SetDlgItem|SendDlgItem"
        "|CheckDlgButton|IsDlgButtonChecked|WM_INITDIALOG|RT_DIALOG|RT_MENU|HMENU|CreateMenu"
        "|CreatePopupMenu|AppendMenu|InsertMenu|ModifyMenu|LoadMenu|TrackPopupMenu|SetMenu|GetMenu"
        "|DrawMenuBar|DestroyMenu|EnableMenuItem|CheckMenu|WS_CHILD|InitCommonControls"
        "|CreateStatusWindow|CreateToolbarEx|CreateUpDownControl|TRACKBAR_CLASS|TOOLBARCLASSNAME"
        "|WC_(BUTTON|EDIT|STATIC|LISTBOX|COMBOBOX|SCROLLBAR|LISTVIEW|TREEVIEW|TABCONTROL)")
    string(REGEX MATCHALL "(${native})[A-Za-z0-9_]*" widgets "${code}")
    list(APPEND found ${widgets})
    if(lower MATCHES "createwindow(ex)?[aw]?" AND
       lower MATCHES "\"(button|edit|static|listbox|combobox(ex32)?|scrollbar|richedit[a-z0-9]*|sys(listview|treeview|tabcontrol)32)\"")
        list(APPEND found "standard control class")
    endif()
    if(lower MATCHES "webview|electron")
        list(APPEND found "embedded browser")
    endif()
    if(NOT path MATCHES "${host_files}")
        string(CONCAT platform
            "_+WIN(32|64|NT)[A-Za-z0-9_]*|WIN32|WIN64|WINVER|_MSC_VER|__declspec|__APPLE__|__linux__"
            "|__unix__|NOMINMAX|WIN32_LEAN_AND_MEAN|HWND|HDC|HINSTANCE|HMODULE|HBITMAP|HFONT|HBRUSH"
            "|HICON|HCURSOR|HGLOBAL|HANDLE|HRESULT|WPARAM|LPARAM|LRESULT|DWORD|WORD|BYTE|UINT|UINT32"
            "|UINT64|BOOL|LONG|RECT|POINT|COLORREF|WCHAR|LPCWSTR|LPWSTR|WINAPI|CALLBACK|WNDCLASS"
            "|WNDCLASSEX|WNDPROC|PAINTSTRUCT|POINTER_PEN_INFO|WM_[A-Z0-9_]+|VK_[A-Z0-9_]+|WS_[A-Z0-9_]+"
            "|GetLastError|GetKeyState|GetAsyncKeyState|GetClientRect|SendMessage|PostMessage|CreateWindowEx"
            "|CreateWindow|DefWindowProc|GetOpenFileName|GetSaveFileName|GetDpiForWindow|InvalidateRect"
            "|GetModuleHandle|MultiByteToWideChar|WideCharToMultiByte|CreateProcess|ShellExecute|Gdiplus|winrt"
            "|GetDC|ReleaseDC|BeginPaint|EndPaint|CreateFile|LoadCursor|SetFocus|SetWindowPos|SetTimer"
            "|KillTimer|GetTickCount64|GetWindowLongPtr|SetWindowLongPtr|ScreenToClient|DrawText|FillRect")
        if(code MATCHES "(^|[^A-Za-z0-9_])(${platform})[AW]?([^A-Za-z0-9_]|$)")
            list(APPEND found "platform token ${CMAKE_MATCH_2}")
        endif()
        if(code MATCHES "([^A-Za-z0-9_]|^)(RGB|GetRValue|GetGValue|GetBValue)[ \t]*\\(")
            list(APPEND found "platform macro ${CMAKE_MATCH_2}")
        endif()
        string(CONCAT headers
            "(win|d2d|d3d|dxgi|dwrite|ole|shell|shl|shobj|commdlg|commctrl|gdiplus|unknwn|objbase"
            "|tchar|imm|uxtheme|dwmapi|afx|unistd|pthread|fcntl|wayland)[a-z0-9_-]*\\.h"
            "|(winrt|sys|x11|gtk|qtwidgets|cocoa|appkit|coregraphics)/[^>\"]+")
        if(lower MATCHES "(#[ \t]*include|#[ \t]*import|__has_include[ \t]*\\()[ \t]*[<\"](${headers})[>\"]")
            list(APPEND found "platform header ${CMAKE_MATCH_2}")
        endif()
    endif()
    list(REMOVE_DUPLICATES found)
    set(${output} "${found}" PARENT_SCOPE)
endfunction()

function(check_ui root common_only)
    file(GLOB sources LIST_DIRECTORIES false RELATIVE "${root}" "${root}/*")
    file(GLOB_RECURSE nested RELATIVE "${root}" "${root}/product/*" "${root}/modules/*")
    list(APPEND sources ${nested})
    set(errors)
    foreach(path IN LISTS sources)
        string(TOLOWER "${path}" key)
        if(NOT key MATCHES "\\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inl|ipp|inc|ixx|mm|rc2?|dlg|rcinc)$")
            continue()
        endif()
        if(common_only AND key MATCHES "${host_files}")
            continue()
        endif()
        if(IS_SYMLINK "${root}/${path}")
            message(FATAL_ERROR "Unexpected source link: ${path}")
        endif()
        if(key MATCHES "\\.(rc2?|dlg|rcinc)$")
            file(STRINGS "${root}/${path}" code) # Also handles UTF-16 with a BOM.
        else()
            file(READ "${root}/${path}" code)
        endif()
        ui_violations("${key}" "${code}" problems)
        if(problems)
            list(JOIN problems ", " detail)
            string(APPEND errors "\n  ${path} - ${detail}")
        endif()
    endforeach()
    if(errors)
        message(FATAL_ERROR "UI boundary violations:${errors}")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    check_ui("${root}" "${COMMON_ONLY}")
endif()
