void gameCards(Painter& p, Layout l, int y) {
    const auto [x, end] = l;
    const int footer = app.height - statusHeight - 37;
    const RECT clip{x, y, end, std::max(y, footer - 8)};
    app.scrollLimit = std::max(0, 509 - static_cast<int>(clip.bottom - clip.top));
    app.scroll = std::clamp(app.scroll, 0, app.scrollLimit);
    const auto fixedHits = app.hits.size();
    const int saved = SaveDC(p.dc);
    IntersectClipRect(p.dc, clip.left, clip.top, clip.right, clip.bottom);
    y -= app.scroll;
    const int gap = 16, width = (end - x - gap) / 2;
    for (const W id : {W(L"fortnite"), W(L"cs2")}) {
        const bool fort = id == L"fortnite";
        const int left = fort ? x : x + width + gap, right = fort ? x + width : end;
        const int inner = left + 15, edge = right - 15, mid = (inner + edge) / 2;
        const COLORREF color = fort ? accent : amber;
        const auto selection = app.profileChoices.at(id);
        const bool maximum = selection.preset == GamePreset::maximumFps;
        const bool dx12 = app.fortRenderer == FortniteRenderer::directX12;
        const int configState = state(id), nvState = state(id + L"-nvidia");
        const auto data = app.games.find(id);
        const bool found = data != app.games.end() && !data->second.configs.empty();
        const bool editable = !app.busy;
        const auto half = [&](int top, int bottom, bool second) {
            return RECT{second ? mid + 3 : inner, y + top, second ? edge : mid - 3, y + bottom};
        };
        const auto chip = [&](int top, int bottom, bool second, const W& text, const W& action, bool selected) {
            button(p, half(top, bottom, second), text, action,
                selected ? ButtonStyle::selected : ButtonStyle::secondary, editable);
        };

        p.surface({left, y, right, y + 509}, panel, RGB(20, 23, 38), border, 19);
        const RECT cover{left + 1, y + 1, right - 1, y + 102};
        p.surface(cover, fort ? RGB(60, 47, 101) : RGB(79, 48, 45),
            fort ? RGB(30, 29, 59) : RGB(46, 31, 45), fort ? RGB(113, 94, 166) : RGB(137, 85, 73), 18);
        p.glow({right - 222, y - 72, right + 70, y + 151}, fort ? RGB(154, 99, 238) : RGB(242, 124, 76), 111, &cover);
        artwork(p, cover, false, !fort);
        p.glyph(fort ? Glyph::gamepad : Glyph::bolt, left + 18, y + 13, color, 20);
        p.text(fort ? L"Fortnite" : L"Counter-Strike 2", {left + 18, y + 35, right - 11, y + 75}, 29, ink, FW_BOLD);
        const W current = found && fort && !data->second.renderer.empty() ? L"Конфиг · " + data->second.renderer :
            configState == 2 ? L"Конфиг менялся после применения" : configState == 1 ? L"Настройки сохранены в конфиге" :
            found ? L"Конфиг найден" : L"Запустите игру один раз";
        p.text(current,
            {left + 19, y + 77, right - 12, y + 94}, 11, color, FW_SEMIBOLD);

        if (fort) {
            chip(116, 149, false, L"Performance", L"fort-performance", !dx12);
            chip(116, 149, true, L"DirectX 12", L"fort-dx12", dx12);
        } else {
            p.glyph(Glyph::gamepad, inner + 2, y + 124, color, 18);
            p.text(L"Профиль для текущей учётной записи Steam",
                {inner + 27, y + 116, edge, y + 149}, 13, quiet, FW_SEMIBOLD);
        }
        chip(158, 191, false, L"FPS + качество", L"preset-quality:" + id, !maximum);
        chip(158, 191, true, L"Максимум FPS", L"preset-max:" + id, maximum);
        const W description = fort
            ? maximum ? L"Низкие текстуры и эффекты. 3D-разрешение и яркость сохранены."
                      : L"Средние текстуры, дальняя прорисовка. 3D-разрешение и яркость сохранены."
            : maximum ? L"Низкая графика, контраст игроков. Режим экрана и яркость сохранены."
                      : L"2× MSAA, анизотропная фильтрация 4× и тени игроков.";
        p.text(description, {inner, y + 199, edge, y + 234}, 12, quiet, FW_NORMAL, DT_WORDBREAK);
        const W limit = selection.fpsLimit ? std::to_wstring(selection.fpsLimit) + L" FPS" : L"Без лимита";
        p.text(L"Лимит кадров", {inner, y + 232, mid, y + 264}, 12, quiet, FW_SEMIBOLD);
        button(p, half(232, 264, true), limit, L"fps-next:" + id, ButtonStyle::secondary, editable && found, Glyph::arrow);
        p.line(inner, y + 273, edge, y + 273, border);

        p.text(L"ПРОФИЛЬ NVIDIA", {inner, y + 280, edge, y + 299}, 11, color, FW_SEMIBOLD);
        if (nvState)
            p.text(nvState == 1 ? L"Сохранён" : L"Изменён", {mid, y + 280, edge, y + 299}, 11, nvState == 1 ? mint : amber,
                FW_NORMAL, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        chip(307, 340, false, L"Минимальный", L"driver-min:" + id, !selection.nvidiaMaximum);
        chip(307, 340, true, L"Максимум FPS", L"driver-max:" + id, selection.nvidiaMaximum);
        p.text(!app.nvidia ? L"Драйвер NVIDIA недоступен" : selection.nvidiaMaximum
            ? L"Макс. питание и герцовка · VSync выкл."
            : L"Вертикальной синхронизацией управляет игра.",
            {inner, y + 343, edge, y + 369}, 11, dim);

        button(p, {inner, y + 375, edge, y + 418}, L"Применить игру и NVIDIA",
            L"both:" + id, ButtonStyle::primary, editable && found, Glyph::bolt);
        button(p, half(425, 459, false), L"Только игра", L"game:" + id, ButtonStyle::secondary, editable && found);
        button(p, half(425, 459, true), L"Только NVIDIA", L"nv:" + id, ButtonStyle::secondary, editable && app.nvidia);
        if (configState || nvState) {
            if (configState) button(p, half(467, 496, false), L"Откатить игру", L"undo-game:" + id, ButtonStyle::plain, editable);
            if (nvState) button(p, half(467, 496, true), L"Откатить NVIDIA", L"undo-nv:" + id, ButtonStyle::plain, editable);
        } else {
            p.text(L"Исходные параметры сохраняются перед записью.", {inner, y + 468, edge, y + 494}, 11, dim);
        }
    }
    RestoreDC(p.dc, saved);
    auto begin = app.hits.begin() + fixedHits;
    app.hits.erase(std::remove_if(begin, app.hits.end(), [&](Hit& action) {
        return !IntersectRect(&action.box, &action.box, &clip);
    }), app.hits.end());
    scrollbar(p, clip, 509);
    p.glyph(Glyph::shield, x, footer + 7, dim, 17);
    p.text(L"Закройте игру перед применением настроек.", {x + 25, footer, end - 196, footer + 34}, 13, quiet);
    button(p, {end - 192, footer, end, footer + 33}, L"Копировать флаги Epic", L"fort-launch",
        ButtonStyle::secondary, !app.busy, Glyph::copy);
}
