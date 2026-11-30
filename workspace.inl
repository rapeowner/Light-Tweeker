bool isScrollable(Page page) { return page == Page::tweaks || page == Page::tools || page == Page::recovery; }

Glyph categoryGlyph(const W& category) {
    if (category == L"Игры") return Glyph::gamepad;
    if (category == L"Система") return Glyph::cpu;
    if (category == L"Графика") return Glyph::gpu;
    if (category == L"Сеть") return Glyph::network;
    if (category == L"Хранилище") return Glyph::disk;
    if (category == L"Загрузка") return Glyph::bolt;
    if (category == L"Ввод") return Glyph::mouse;
    return Glyph::shield;
}
const std::array<const wchar_t*, 8> categories{
    L"Игры", L"Графика", L"Система", L"Ввод", L"Сеть", L"Хранилище", L"Загрузка", L"Приватность"
};
W snapshotTitle(const W& id) {
    for (const auto& item : app.catalog) if (item.id == id) return item.title;
    if (id == L"fortnite") return L"Fortnite · настройки игры";
    if (id == L"cs2") return L"Counter-Strike 2 · настройки игры";
    if (id == L"fortnite-nvidia") return L"Fortnite · профиль NVIDIA";
    if (id == L"cs2-nvidia") return L"Counter-Strike 2 · профиль NVIDIA";
    return id;
}

void toggle(Painter& p, RECT box, int level, const W& id, bool enabled) {
    const W action = L"item:" + id;
    const auto choice = app.pending.find(id);
    const bool pending = choice != app.pending.end();
    if (level >= 2 && !pending) {
        button(p, box, level == 2 ? L"Откатить" : L"В Windows", action, ButtonStyle::secondary, enabled);
        return;
    }
    const bool on = pending ? choice->second : level == 1, hover = enabled && hovering(box);
    const double position = app.animation.sample(L"toggle/" + id, on ? 1 : 0, 190, level == 1 ? 1 : 0);
    const double light = hoverLevel(action, hover);
    if (position != (on ? 1 : 0) || light != (hover ? 1 : 0)) p.animateRegion(box);
    const int y = (box.top + box.bottom) / 2;
    p.text(pending ? on ? L"Включить" : L"Отключить" : on ? L"Включён" : L"Выключен",
        {box.left, box.top, box.right - 51, box.bottom}, 12, pending ? amber : enabled && on ? RGB(177, 192, 255) : dim,
        FW_SEMIBOLD, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    p.surface({box.right - 42, y - 11, box.right, y + 11},
        mix(mix(RGB(38, 47, 76), RGB(65, 78, 125), light), RGB(139, 156, 255), position),
        mix(RGB(28, 37, 64), RGB(86, 107, 242), position),
        mix(RGB(73, 86, 133), RGB(163, 179, 255), position), 12);
    p.dot(static_cast<float>(box.right - 31 + 20 * position), static_cast<float>(y), 7.0f,
        mix(RGB(178, 192, 222), ink, position));
    if (enabled) hit(box, action);
}

void handoffRow(Painter& p, RECT box, const W& title, const W& subtitle, const W& action, bool complete) {
    const bool hover = hovering(box);
    if (hover) p.round(box, RGB(32, 43, 77), RGB(62, 76, 125), 11);
    const int x = box.left, y = box.top;
    p.round({x + 10, y + 14, x + 32, y + 36}, complete ? RGB(28, 67, 72) : RGB(41, 51, 84),
        complete ? RGB(54, 118, 118) : RGB(78, 90, 140), 7);
    p.glyph(complete ? Glyph::check : Glyph::arrow, x + 14, y + 18, complete ? mint : accent, 14);
    p.text(title, {x + 42, y + 7, box.right - 18, y + 30}, 14, ink, FW_SEMIBOLD);
    p.text(subtitle, {x + 42, y + 33, box.right - 12, box.bottom - 5}, 12, quiet, FW_NORMAL,
        DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    hit(box, action);
}

void toolTile(Painter& p, RECT box, Glyph icon, const W& title, const W& detail, const W& action,
              COLORREF base, COLORREF color, bool enabled) {
    const bool hover = enabled && hovering(box);
    const double light = hoverLevel(action, hover);
    if (light != (hover ? 1 : 0)) p.animateRegion(box);
    p.surface(box, base, RGB(20, 25, 48), color, 12);
    p.glow({box.left - 30, box.top - 47, box.right + 70, box.bottom + 25}, color,
        static_cast<BYTE>(53 + 58 * light), &box, 12);
    const int size = std::clamp(static_cast<int>(box.bottom - box.top) - 63, 26, 76);
    const auto soft = RGB((GetRValue(base) + GetRValue(color)) / 2, (GetGValue(base) + GetGValue(color)) / 2,
        (GetBValue(base) + GetBValue(color)) / 2);
    p.glyph(icon, box.right - size - 11, box.top + 13, soft, static_cast<float>(size));
    p.glyph(icon, box.left + 11, box.top + 10, enabled ? ink : dim, 22);
    p.text(title, {box.left + 11, box.bottom - 46, box.right - 8, box.bottom - 23}, 14, enabled ? ink : quiet, FW_SEMIBOLD);
    p.text(detail, {box.left + 11, box.bottom - 27, box.right - 8, box.bottom - 8}, 11, quiet);
    if (enabled) hit(box, action);
}

void dashboard(Painter& p, Layout layout, int y) {
    const auto [x, end] = layout;
    const int gap = 15, full = end - x;
    const int leftEnd = x + (full - gap) * 57 / 100, right = leftEnd + gap;
    const int bottom = app.height - statusHeight - 15, tileBottom = y + 121;
    const int leftWidth = leftEnd - x, metricWidth = (leftWidth - 20) / 3;
    meter(p, {x, y, x + metricWidth, tileBottom}, Glyph::cpu, L"Процессор", L"Общая загрузка", app.cpu, mint);
    meter(p, {x + metricWidth + 10, y, x + 2 * metricWidth + 10, tileBottom}, Glyph::gpu,
        L"Видеокарта", L"Пик по движкам", app.gpu, blue);
    meter(p, {x + 2 * (metricWidth + 10), y, leftEnd, tileBottom}, Glyph::memory, L"ОЗУ",
        app.total > 0 ? gib(app.used) + L" / " + gib(app.total) + L" ГиБ" : L"Ожидание", app.memory, accent);

    const int heroY = tileBottom + gap, heroBottom = heroY + 180, lowerY = heroBottom + gap;
    const RECT hero{x, heroY, leftEnd, heroBottom};
    p.surface(hero, RGB(43, 55, 111), RGB(24, 32, 66), RGB(85, 105, 166), 18);
    p.glow({leftEnd - 315, heroY - 90, leftEnd + 115, heroBottom + 105},
        RGB(98, 103, 230), 130, &hero, 18);
    artwork(p, hero, true);
    p.surface({x + 1, heroY + 1, leftEnd - 1, heroBottom - 1},
        RGB(27, 34, 79), RGB(20, 28, 55), RGB(64, 79, 132), 18, 66);
    p.text(L"Подготовьте ПК к игре", {x + 18, heroY + 17, leftEnd - 12, heroY + 66}, 31, ink, FW_BOLD);
    p.text(L"Игровой режим, захват и выбор GPU.", {x + 19, heroY + 70, leftEnd - 16, heroY + 96}, 13, quiet);
    button(p, {x + 18, heroY + 116, x + 208, heroY + 157}, L"Начать оптимизацию", L"recommended",
        ButtonStyle::primary, !app.busy, Glyph::bolt);

    p.surface({right, y, end, heroBottom}, RGB(24, 34, 65), RGB(17, 24, 47), border, 18);
    p.text(L"Первые действия", {right + 17, y + 14, end - 16, y + 48}, 21, ink, FW_SEMIBOLD);
    const int step = (heroBottom - y - 65) / 3;
    const bool anyApplied = activeCount() > 0;
    const bool configApplied = state(L"fortnite") == 1 || state(L"cs2") == 1;
    const auto leftRow = right + 7, rightRow = end - 7;
    auto row = [&](int i) { return RECT{leftRow, y + 51 + i * step, rightRow, y + 49 + (i + 1) * step}; };
    handoffRow(p, row(0), L"Настройте Windows", L"Выберите оптимальный набор или включайте твики по одному.", L"nav-tweaks", anyApplied);
    handoffRow(p, row(1), L"Выберите профиль игры", L"Fortnite Performance Mode и профиль настроек CS2.", L"nav-games", configApplied);
    handoffRow(p, row(2), L"Проверьте резервные копии", L"Исходные настройки доступны для восстановления.", L"nav-recovery", !app.snapshots.empty());

    p.surface({x, lowerY, leftEnd, bottom}, RGB(24, 34, 65), RGB(16, 24, 46), border, 17);
    p.text(L"Инструменты", {x + 15, lowerY + 8, leftEnd - 149, lowerY + 43}, 18, ink, FW_SEMIBOLD);
    button(p, {leftEnd - 146, lowerY + 9, leftEnd - 11, lowerY + 42}, L"Все инструменты", L"nav-tools", ButtonStyle::plain);
    const int toolWidth = (leftWidth - 48) / 3, tileY = lowerY + 49;
    toolTile(p, {x + 14, tileY, x + 14 + toolWidth, bottom - 13}, Glyph::pulse,
        L"Таймеры", L"Период и частота", L"item:system-clock", RGB(35, 48, 100), RGB(128, 151, 240), !app.busy);
    toolTile(p, {x + 24 + toolWidth, tileY, x + 24 + toolWidth * 2, bottom - 13}, Glyph::gpu,
        L"Драйверы", L"Устройства и версии", L"item:drivers", RGB(64, 42, 105), RGB(150, 121, 216), !app.busy);
    toolTile(p, {x + 34 + toolWidth * 2, tileY, leftEnd - 14, bottom - 13}, Glyph::pulse,
        L"Звук", L"Задержка аудио", L"item:audio", RGB(27, 69, 91), RGB(103, 180, 206), !app.busy);

    p.surface({right, lowerY, end, bottom}, RGB(24, 34, 65), RGB(16, 24, 46), border, 17);
    p.text(L"Восстановление", {right + 16, lowerY + 9, end - 12, lowerY + 44}, 18, ink, FW_SEMIBOLD);
    const int rowMid = (right + end) / 2;
    p.text(std::to_wstring(app.snapshots.size()), {right + 16, lowerY + 48, rowMid, lowerY + 85},
        29, ink, FW_BOLD, DT_SINGLELINE | DT_VCENTER, true);
    p.text(std::to_wstring(activeCount()), {rowMid + 7, lowerY + 48, end - 12, lowerY + 85},
        29, accent, FW_BOLD, DT_SINGLELINE | DT_VCENTER, true);
    p.text(L"Записи для отката", {right + 16, lowerY + 86, rowMid, lowerY + 106}, 12, dim);
    p.text(L"Активные твики", {rowMid + 7, lowerY + 86, end - 8, lowerY + 106}, 12, dim);
    button(p, {right + 15, bottom - 44, end - 15, bottom - 12}, L"Открыть журнал", L"nav-recovery", ButtonStyle::secondary, true, Glyph::undo);
}

void filterRow(Painter& p, RECT box, const W& label, Glyph glyph, const W& action, bool selected, int count = -1) {
    const bool hover = hovering(box);
    if (selected || hover)
        p.surface(box, selected ? RGB(51, 64, 123) : RGB(37, 48, 84), selected ? RGB(39, 50, 105) : RGB(25, 35, 65),
            selected ? RGB(88, 109, 183) : border, 9);
    p.glyph(glyph, box.left + 8, (box.top + box.bottom) / 2 - 8, selected ? RGB(202, 214, 255) : dim, 16);
    p.text(label, {box.left + 31, box.top, box.right - (count >= 0 ? 33 : 5), box.bottom},
        13, selected ? ink : quiet, selected ? FW_SEMIBOLD : FW_NORMAL);
    if (count >= 0) p.text(std::to_wstring(count), {box.right - 31, box.top, box.right - 8, box.bottom},
        11, selected ? ink : dim, FW_NORMAL, DT_RIGHT | DT_SINGLELINE | DT_VCENTER, true);
    hit(box, action);
}

void scrollbar(Painter& p, RECT clip, int fullHeight) {
    const int height = clip.bottom - clip.top;
    if (!app.scrollLimit || height <= 0) return;
    const int knob = std::min(height, std::max(24, height * height / fullHeight));
    const int top = clip.top + (height - knob) * app.scroll / app.scrollLimit;
    app.scrollTrack = {clip.right, clip.top, clip.right + 13, clip.bottom};
    app.scrollThumb = {clip.right, top, clip.right + 13, top + knob};
    const auto color = app.scrollDrag >= 0 || hovering(app.scrollTrack) ? accent : RGB(94, 110, 160);
    p.round({clip.right + 4, top, clip.right + 8, top + knob}, color, color, 3);
}

void filterPanel(Painter& p, Layout layout, bool tools, int total) {
    const int end = layout.x + categoryWidth(layout), x = layout.x, y = 91;
    std::map<W, int> counts;
    for (const auto& item : app.catalog)
        if (static_cast<bool>(item.action) == tools) ++counts[item.category];
    const int line = 33, start = y + 43;
    const auto visible = static_cast<int>(counts.size());
    const int bottom = start + (visible + (tools ? 1 : 2)) * line + 8;
    p.surface({x, y, end, bottom}, RGB(23, 33, 63), RGB(16, 24, 47), border, 16);
    p.text(L"Категории", {x + 13, y + 10, end - 12, y + 37}, 17, ink, FW_SEMIBOLD);
    auto row = [&](int i) { return RECT{x + 7, start + i * line, end - 7, start + (i + 1) * line - 3}; };
    filterRow(p, row(0), tools ? L"Все инструменты" : L"Все твики", Glyph::dashboard, L"category:",
        app.category.empty() && !app.activeOnly, total);
    int i = 1;
    if (!tools) filterRow(p, row(i++), L"Активные", Glyph::check, L"active-filter", app.activeOnly, activeCount());
    for (const auto* category : categories) {
        const auto entry = counts.find(category);
        if (entry != counts.end())
            filterRow(p, row(i++), category, categoryGlyph(category), L"category:" + W(category), app.category == category, entry->second);
    }
    if (!tools) {
        const int quickY = bottom + 12, quickEnd = std::min(app.height - statusHeight - 14, quickY + 108);
        if (quickEnd - quickY < 90) return;
        p.surface({x, quickY, end, quickEnd}, RGB(34, 44, 86), RGB(20, 29, 56), RGB(68, 85, 137), 16);
        p.text(L"Быстрый набор", {x + 12, quickY + 9, end - 10, quickY + 39}, 16, ink, FW_SEMIBOLD);
        p.text(L"Рекомендуемые твики", {x + 12, quickY + 36, end - 10, quickY + 57}, 12, quiet);
        button(p, {x + 10, quickEnd - 42, end - 10, quickEnd - 10}, L"Оптимизировать", L"recommended",
            ButtonStyle::primary, !app.busy, Glyph::bolt);
    }
}

void list(Painter& p, Layout layout, bool tools) {
    const auto search = searchBox(layout);
    const int x = search.left, end = layout.end, y = listTop;
    const int bottom = app.height - statusHeight - (tools ? 13 : 65);
    p.round(search, fieldColor, GetFocus() && GetFocus() == app.search ? accent : border, 11);
    p.glyph(Glyph::search, search.left + 11, search.top + 12, dim, 17);
    if (!app.window)
        p.text(app.query.empty() ? L"Поиск по названию" : app.query, {search.left + 35, search.top, search.right - 10, search.bottom}, 13, dim);
    button(p, {end - 111, search.top, end, search.bottom}, L"Обновить", L"refresh", ButtonStyle::secondary, !app.busy, Glyph::undo);

    int total = 0, found = 0;
    std::map<W, std::vector<const Item*>> groups;
    const W query = lower(trim(app.query));
    for (const auto& item : app.catalog) {
        if (static_cast<bool>(item.action) != tools) continue;
        ++total;
        if (!app.category.empty() && app.category != item.category) continue;
        const int value = state(item.id);
        if (app.activeOnly && value != 1) continue;
        if (!query.empty() && lower(item.title + L" " + item.description + L" " + item.category).find(query) == W::npos) continue;
        groups[item.category].push_back(&item);
        ++found;
    }
    filterPanel(p, layout, tools, total);
    if (!tools) {
        const int toolbarTop = bottom + 9, toolbarBottom = app.height - statusHeight - 9;
        const RECT toolbar{x, toolbarTop, end, toolbarBottom};
        const double activity = app.animation.update(app.animation.apply, app.pending.empty() ? 0 : 1, 210);
        if (app.animation.apply.running(app.animation.now)) p.animateRegion(toolbar);
        p.surface(toolbar, mix(RGB(27, 37, 72), RGB(31, 41, 86), activity), RGB(20, 28, 54),
            mix(border, RGB(93, 106, 199), activity), 12);
        if (activity > 0)
            p.glow({end - 270, toolbarTop - 40, end + 55, toolbarBottom + 40}, RGB(111, 130, 251),
                static_cast<BYTE>(57 * activity), &toolbar, 12);
        p.text(app.pending.empty() ? L"Нет выбранных изменений" : L"К применению: " + std::to_wstring(app.pending.size()),
            {x + 13, toolbarTop, end - 207, toolbarBottom}, 13, app.pending.empty() ? quiet : amber, FW_SEMIBOLD);
        const bool ready = !app.pending.empty() && !app.busy;
        button(p, {end - 197, toolbarTop + 6, end - 118, toolbarBottom - 6}, L"Сбросить", L"discard-selected",
            ButtonStyle::plain, ready);
        button(p, {end - 111, toolbarTop + 6, end - 7, toolbarBottom - 6}, L"Применить", L"apply-selected",
            ButtonStyle::primary, ready);
    }
    p.text(std::to_wstring(found) + L" из " + std::to_wstring(total), {x, y - 13, end, y + 5},
        11, dim, FW_NORMAL, DT_RIGHT | DT_SINGLELINE | DT_VCENTER, true);
    const RECT clip{x, y + 10, end - 12, bottom};
    constexpr int heading = 33, expandedHeight = 49;
    int height = rowHeight * found + heading * static_cast<int>(groups.size());
    auto expansion = [&](const W& id) {
        const double goal = app.expandedItem == id ? 1 : 0;
        const double value = app.animation.sample(L"expand/" + id, goal, 235, 0);
        if (value != goal) p.animateRegion({clip.left, clip.top, end, clip.bottom});
        return value;
    };
    for (const auto& [category, records] : groups)
        for (const auto item : records) height += static_cast<int>(std::lround(expandedHeight * expansion(item->id)));
    app.scrollLimit = std::max(0, height - static_cast<int>(clip.bottom - clip.top));
    app.scroll = std::clamp(app.scroll, 0, app.scrollLimit);
    if (!found) {
        const int center = (x + end) / 2;
        p.surface({x, y + 22, end, y + 181}, panel, sidebar, border, 15);
        p.glyph(Glyph::search, center - 11, y + 42, accent, 22);
        p.text(L"Ничего не найдено", {x, y + 71, end, y + 103}, 19, ink, FW_SEMIBOLD, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        button(p, {center - 80, y + 117, center + 80, y + 153}, L"Сбросить фильтры", L"reset-filter");
        return;
    }

    const int saved = SaveDC(p.dc);
    IntersectClipRect(p.dc, clip.left, clip.top, clip.right, clip.bottom);
    int top = clip.top - app.scroll;
    for (const auto* name : categories) {
        const auto group = groups.find(name);
        if (group == groups.end()) continue;
        if (top + heading > clip.top && top < clip.bottom) {
            p.text(name, {x + 2, top, end - 58, top + 29}, 16, ink, FW_SEMIBOLD);
        }
        top += heading;
        for (const auto item : group->second) {
            const int current = state(item->id);
            const double expanded = expansion(item->id);
            const int size = rowHeight + static_cast<int>(std::lround(expandedHeight * expanded)), next = top + size;
            if (next >= clip.top && top < clip.bottom) {
                const RECT card{x, top, clip.right - 1, next - 6};
                const double light = hoverLevel(L"card/" + item->id, hovering(card));
                if (light != (hovering(card) ? 1 : 0)) p.animateRegion(card);
                const auto surface = mix(RGB(21, 29, 55), RGB(29, 40, 74), std::max(light, expanded));
                p.surface(card, surface, RGB(16, 24, 47), mix(border, RGB(70, 89, 149), light), 12);
                const RECT description{x + 4, top + 3, clip.right - 151, top + 47};
                const RECT action{clip.right - 146, top + 10, clip.right - 13, top + 41};
                p.round({x + 11, top + 11, x + 40, top + 40}, RGB(34, 47, 84), RGB(58, 74, 121), 7);
                p.glyph(categoryGlyph(item->category), x + 17, top + 17, current == 1 ? mint : accent, 17);
                p.text(item->title, {x + 50, top + 4, description.right - 23, top + 46}, 14, ink, FW_SEMIBOLD);
                p.glyph(Glyph::down, description.right - 17, top + 18, mix(dim, accent, expanded),
                    14, static_cast<float>(180 * expanded));
                if (description.top >= clip.top && description.bottom <= clip.bottom) hit(description, L"detail:" + item->id);
                if (action.top >= clip.top && action.bottom <= clip.bottom) {
                    if (tools) button(p, action, L"Запустить", L"item:" + item->id, ButtonStyle::secondary, !app.busy);
                    else toggle(p, action, current, item->id, !app.busy);
                }
                if (next - top > rowHeight + 9) {
                    p.line(x + 50, top + 48, clip.right - 14, top + 48, border);
                    const W detail = item->description + (item->reboot ? L" Может потребоваться перезапуск." : L"");
                    p.text(detail, {x + 50, top + 54, clip.right - 13, next - 9}, 12, mix(surface, quiet, expanded),
                        FW_NORMAL, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
                }
            }
            top = next;
        }
    }
    RestoreDC(p.dc, saved);
    scrollbar(p, clip, height);
}

void recovery(Painter& p, Layout layout, int y) {
    const auto [x, end] = layout;
    const int bottom = app.height - statusHeight - 16;
    p.surface({x, y, end, y + 92}, RGB(29, 43, 78), RGB(20, 29, 58), RGB(65, 83, 131), 15);
    p.glyph(Glyph::undo, x + 16, y + 24, accent, 30);
    p.text(L"Журнал восстановления", {x + 61, y + 13, end - 155, y + 46}, 22, ink, FW_SEMIBOLD);
    p.text(L"Light Tweeker сохраняет исходные значения перед применением настроек.",
        {x + 61, y + 50, end - 116, y + 71}, 13, quiet);
    button(p, {end - 118, y + 23, end - 14, y + 61}, L"Обновить", L"refresh", ButtonStyle::secondary, !app.busy);
    const int list = y + 118;
    p.text(L"Сохранённые записи", {x + 2, list - 14, end - 80, list + 17}, 17, ink, FW_SEMIBOLD);
    p.text(std::to_wstring(app.snapshots.size()), {end - 72, list - 14, end - 2, list + 17}, 13, dim, FW_SEMIBOLD,
        DT_RIGHT | DT_SINGLELINE | DT_VCENTER, true);
    if (app.snapshots.empty()) {
        const int center = (x + end) / 2;
        p.surface({x, list + 29, end, list + 199}, panel, sidebar, border, 15);
        p.glyph(Glyph::shield, center - 13, list + 54, accent, 26);
        p.text(app.busy ? L"Проверяем сохранённые записи…" : L"Пока нет записей для отката",
            {x, list + 88, end, list + 119}, 18, ink, FW_SEMIBOLD, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        if (!app.busy)
            button(p, {center - 91, list + 137, center + 91, list + 176}, L"Открыть твики", L"nav-tweaks");
        app.scroll = app.scrollLimit = 0;
        return;
    }
    const RECT clip{x, list + 27, end - 12, bottom};
    const int height = static_cast<int>(app.snapshots.size()) * rowHeight;
    app.scrollLimit = std::max(0, height - static_cast<int>(clip.bottom - clip.top));
    app.scroll = std::clamp(app.scroll, 0, app.scrollLimit);
    const int saved = SaveDC(p.dc);
    IntersectClipRect(p.dc, clip.left, clip.top, clip.right, clip.bottom);
    int top = clip.top - app.scroll;
    for (const auto& id : app.snapshots) {
        if (top + rowHeight > clip.top && top < clip.bottom) {
            p.surface({x, top, clip.right - 1, top + rowHeight - 6}, RGB(25, 36, 65), sidebar, border, 12);
            p.glyph(Glyph::undo, x + 14, top + 15, accent, 20);
            p.text(snapshotTitle(id), {x + 45, top + 3, clip.right - 140, top + 29}, 14, ink, FW_SEMIBOLD);
            p.text(state(id) == 2 ? L"Настройка менялась после применения" : L"Исходные значения сохранены",
                {x + 45, top + 28, clip.right - 140, top + 47}, 12, state(id) == 2 ? amber : dim);
            if (top + 9 >= clip.top && top + 43 <= clip.bottom)
                button(p, {clip.right - 128, top + 9, clip.right - 10, top + 43},
                    L"Восстановить", L"snapshot:" + id, ButtonStyle::secondary, !app.busy);
        }
        top += rowHeight;
    }
    RestoreDC(p.dc, saved);
    scrollbar(p, clip, height);
}
