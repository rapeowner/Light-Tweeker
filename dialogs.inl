struct DialogData {
    W title, body;
    bool confirm = false, issue = false, accepted = false;
    int dpi = 96;
    HBRUSH field = nullptr;
    HFONT font = nullptr;
};
constexpr int dialogText = 91, dialogSecondary = 92, dialogPrimary = 93;
HMENU controlId(int id) { return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)); }

int dialogPx(const DialogData& data, int v) { return MulDiv(v, data.dpi, 96); }
int dialogUnit(const DialogData& data, int v) { return MulDiv(v, 96, data.dpi); }
W windowsText(const W& text) {
    W result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) result.push_back(L'\r');
        result.push_back(text[i]);
    }
    return result;
}
bool copyText(HWND owner, const W& text) {
    struct Clipboard { ~Clipboard() { CloseClipboard(); } };
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    const auto memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    const auto buffer = GlobalLock(memory);
    if (!buffer) { GlobalFree(memory); return false; }
    CopyMemory(buffer, text.c_str(), bytes);
    GlobalUnlock(memory);
    if (!OpenClipboard(owner)) { GlobalFree(memory); return false; }
    Clipboard opened;
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) { GlobalFree(memory); return false; }
    return true;
}
void placeDialog(HWND window, const DialogData& data) {
    RECT client{};
    GetClientRect(window, &client);
    const int w = dialogUnit(data, client.right), h = dialogUnit(data, client.bottom);
    const auto place = [&](int id, int x, int y, int width, int height) {
        MoveWindow(GetDlgItem(window, id), dialogPx(data, x), dialogPx(data, y),
            dialogPx(data, width), dialogPx(data, height), TRUE);
    };
    if (!data.confirm) place(dialogText, 34, 88, std::max(1, w - 68), std::max(1, h - 162));
    place(dialogSecondary, w - 267, h - 52, 116, 36);
    place(dialogPrimary, w - 141, h - 52, 119, 36);
}
void dialogFont(HWND window, DialogData& data) {
    if (data.confirm) return;
    const auto previous = data.font;
    data.font = CreateFontW(-dialogPx(data, 13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
        CLEARTYPE_QUALITY, 0, L"Consolas");
    SendDlgItemMessageW(window, dialogText, WM_SETFONT, reinterpret_cast<WPARAM>(data.font), TRUE);
    if (previous) DeleteObject(previous);
}
void dialogChrome(Painter& p, const DialogData& data, int w, int h) {
    p.fill({0, 0, w, h}, background);
    p.gradient({0, 0, w, h}, RGB(27, 28, 48), background);
    p.glow({w - 370, -200, w + 230, 220}, RGB(97, 72, 175), 64);
    const auto color = data.issue ? amber : accent;
    p.round({22, 19, 60, 57}, RGB(52, 44, 83), RGB(89, 76, 132), 11);
    p.glyph(data.confirm ? Glyph::shield : Glyph::pulse, 31, 28, color, 20);
    p.text(data.title, {73, 18, w - 22, 59}, 23, ink, FW_SEMIBOLD);
    const RECT body{22, 76, w - 22, h - 65};
    p.round(body, fieldColor, border, 13);
    if (data.confirm) p.text(data.body, {body.left + 14, body.top + 14, body.right - 14, body.bottom - 9},
        14, quiet, FW_NORMAL, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
}
void drawDialogButton(const DRAWITEMSTRUCT& draw, const DialogData& data) {
    const int old = SaveDC(draw.hDC);
    SetMapMode(draw.hDC, MM_ANISOTROPIC);
    SetWindowExtEx(draw.hDC, 96, 96, nullptr);
    SetViewportExtEx(draw.hDC, data.dpi, data.dpi, nullptr);
    const RECT box{0, 0, dialogUnit(data, draw.rcItem.right), dialogUnit(data, draw.rcItem.bottom)};
    {
        Painter p(draw.hDC);
        p.fill(box, background);
        const bool primary = draw.CtlID == dialogPrimary;
        const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
        p.surface(box, primary ? RGB(211, 199, 255) : pressed ? RGB(59, 60, 99) : lightSurface,
            primary ? RGB(165, 143, 245) : panel, primary ? accent : border, 10);
        wchar_t label[80]{};
        GetWindowTextW(draw.hwndItem, label, static_cast<int>(std::size(label)));
        p.text(label, box, 13, primary ? RGB(29, 21, 54) : ink, FW_SEMIBOLD, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        if (draw.itemState & ODS_FOCUS) {
            RECT focus = box;
            InflateRect(&focus, -3, -3);
            DrawFocusRect(draw.hDC, &focus);
        }
    }
    RestoreDC(draw.hDC, old);
}
LRESULT CALLBACK reportProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* start = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(start->lpCreateParams));
    }
    const auto data = reinterpret_cast<DialogData*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!data) return DefWindowProcW(window, msg, wp, lp);
    switch (msg) {
    case WM_CREATE: {
        data->dpi = static_cast<int>(GetDpiForWindow(window));
        const BOOL dark = !lightTheme;
        const COLORREF caption = surfaceTone(RGB(20, 21, 36));
        DwmSetWindowAttribute(window, 20, &dark, sizeof dark);
        DwmSetWindowAttribute(window, 35, &caption, sizeof caption);
        data->field = CreateSolidBrush(surfaceTone(fieldColor));
        if (!data->confirm) CreateWindowExW(0, L"EDIT", data->body.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL,
            0, 0, 1, 1, window, controlId(dialogText), GetModuleHandleW(nullptr), nullptr);
        CreateWindowExW(0, L"BUTTON", data->confirm ? L"Отмена" : L"Копировать",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, window,
            controlId(dialogSecondary), GetModuleHandleW(nullptr), nullptr);
        CreateWindowExW(0, L"BUTTON", data->confirm ? L"Продолжить" : L"Готово",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, window,
            controlId(dialogPrimary), GetModuleHandleW(nullptr), nullptr);
        dialogFont(window, *data);
        placeDialog(window, *data);
        return 0;
    }
    case WM_SIZE: placeDialog(window, *data); InvalidateRect(window, nullptr, FALSE); return 0;
    case WM_DPICHANGED: {
        data->dpi = HIWORD(wp);
        const auto& size = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(window, nullptr, size.left, size.top, size.right - size.left, size.bottom - size.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        dialogFont(window, *data);
        placeDialog(window, *data);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto minmax = reinterpret_cast<MINMAXINFO*>(lp);
        minmax->ptMinTrackSize = {dialogPx(*data, 535), dialogPx(*data, 300)};
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lp)) == dialogText) {
            SetTextColor(reinterpret_cast<HDC>(wp), foregroundTone(quiet));
            SetBkColor(reinterpret_cast<HDC>(wp), surfaceTone(fieldColor));
            return reinterpret_cast<LRESULT>(data->field);
        }
        break;
    case WM_DRAWITEM: drawDialogButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp), *data); return TRUE;
    case WM_COMMAND:
        if (HIWORD(wp) != BN_CLICKED) break;
        if (LOWORD(wp) == dialogPrimary) { data->accepted = true; DestroyWindow(window); return 0; }
        if (LOWORD(wp) == dialogSecondary) {
            if (data->confirm) DestroyWindow(window);
            else {
                SetDlgItemTextW(window, dialogSecondary, copyText(window, data->body) ? L"Скопировано" : L"Повторить");
                InvalidateRect(GetDlgItem(window, dialogSecondary), nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(window, &ps);
        RECT client{};
        GetClientRect(window, &client);
        const int saved = SaveDC(dc);
        SetMapMode(dc, MM_ANISOTROPIC);
        SetWindowExtEx(dc, 96, 96, nullptr);
        SetViewportExtEx(dc, data->dpi, data->dpi, nullptr);
        {
            Painter p(dc);
            dialogChrome(p, *data, dialogUnit(*data, client.right), dialogUnit(*data, client.bottom));
        }
        RestoreDC(dc, saved);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_DESTROY:
        if (data->font) DeleteObject(data->font);
        if (data->field) DeleteObject(data->field);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

bool showDialog(W title, const W& text, bool confirm, bool issue = false) {
    DialogData data{std::move(title), windowsText(text), confirm, issue};
    const int w = physical(confirm ? 566 : 710);
    const int dialogHeight = text.size() > 210 ? 330 : 275;
    const int h = physical(confirm ? dialogHeight : 510);
    RECT owner{};
    GetWindowRect(app.window, &owner);
    const auto window = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"FramePilotReport", data.title.c_str(),
        (confirm ? WS_POPUP | WS_CAPTION | WS_SYSMENU : WS_OVERLAPPEDWINDOW) | WS_CLIPCHILDREN,
        (owner.left + owner.right - w) / 2, (owner.top + owner.bottom - h) / 2, w, h,
        app.window, nullptr, GetModuleHandleW(nullptr), &data);
    if (!window) return false;
    EnableWindow(app.window, FALSE);
    ShowWindow(window, SW_SHOWNORMAL);
    SetFocus(GetDlgItem(window, confirm ? dialogSecondary : dialogText));
    MSG msg{};
    while (IsWindow(window)) {
        const auto result = GetMessageW(&msg, nullptr, 0, 0);
        if (result <= 0) {
            DestroyWindow(window);
            if (!result) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (msg.message == WM_KEYDOWN && (msg.hwnd == window || IsChild(window, msg.hwnd))) {
            if (msg.wParam == VK_ESCAPE) { DestroyWindow(window); continue; }
            if (msg.wParam == 'A' && msg.hwnd == GetDlgItem(window, dialogText) && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(msg.hwnd, EM_SETSEL, 0, -1);
                continue;
            }
            if (msg.wParam == VK_RETURN && msg.hwnd != GetDlgItem(window, dialogText)) {
                const int control = GetDlgCtrlID(msg.hwnd);
                if (control == dialogPrimary || control == dialogSecondary) {
                    SendMessageW(window, WM_COMMAND, MAKEWPARAM(control, BN_CLICKED), reinterpret_cast<LPARAM>(msg.hwnd));
                    continue;
                }
            }
        }
        if (!IsDialogMessageW(window, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(app.window, TRUE);
    SetForegroundWindow(app.window);
    SetFocus(app.window);
    return data.accepted;
}
void report(const W& text, bool error = false) {
    showDialog(error ? L"Детали операции" : L"Отчёт Light Tweeker", text, false, error);
}
bool yes(const W& text) { return showDialog(L"Подтверждение действия", text, true); }
