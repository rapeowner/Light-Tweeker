constexpr int railWidth = 81, headerHeight = 73, statusHeight = 31, listTop = 146, rowHeight = 57;
constexpr auto fieldColor = RGB(21, 29, 54), lightSurface = RGB(35, 44, 77);

enum class Glyph { none, mark, dashboard, sliders, gamepad, pulse, shield, bolt, undo,
                   arrow, down, search, cpu, gpu, memory, network, disk, mouse, eye, copy, check,
                   minimize, maximize, restoreWindow, close };

COLORREF surfaceTone(COLORREF value) {
    if (!lightTheme) return value;
    const int r = GetRValue(value), g = GetGValue(value), b = GetBValue(value);
    const int brightness = (r * 2 + g * 5 + b) / 8;
    const int base = std::clamp(255 - brightness / 4, 194, 255);
    return RGB(std::clamp(base + (r - g) / 5, 0, 255), base, std::clamp(base + (b - g) / 5, 0, 255));
}
COLORREF foregroundTone(COLORREF value) {
    if (!lightTheme) return value;
    const int r = GetRValue(value), g = GetGValue(value), b = GetBValue(value);
    const int brightness = (r * 2 + g * 5 + b) / 8;
    const int base = std::clamp(128 - brightness * 2 / 5, 27, 112);
    return RGB(std::clamp(base + (r - g) / 2, 0, 140), base, std::clamp(base + (b - g) / 2, 0, 145));
}

Gdiplus::Color tint(COLORREF color, BYTE alpha = 255) {
    return {alpha, GetRValue(color), GetGValue(color), GetBValue(color)};
}
Gdiplus::RectF rectf(RECT r) {
    return {static_cast<float>(r.left), static_cast<float>(r.top),
        static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top)};
}
void capsule(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
    const float d = std::min({radius * 2, r.Width, r.Height});
    if (d < 1) { path.AddRectangle(r); return; }
    const float right = r.GetRight() - d, bottom = r.GetBottom() - d;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(right, r.Y, d, d, 270, 90);
    path.AddArc(right, bottom, d, d, 0, 90);
    path.AddArc(r.X, bottom, d, d, 90, 90);
    path.CloseFigure();
}

struct Painter {
    HDC dc;
    HGDIOBJ originalFont;
    explicit Painter(HDC value) : dc(value), originalFont(GetCurrentObject(dc, OBJ_FONT)) { SetBkMode(dc, TRANSPARENT); }
    ~Painter() {
        if (originalFont) SelectObject(dc, originalFont);
    }
    void setup(Gdiplus::Graphics& g) const {
        g.SetPageUnit(Gdiplus::UnitPixel);
        g.ResetTransform();
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    }
    bool visible(const RECT& box) const { return RectVisible(dc, &box) != FALSE; }
    void animateRegion(const RECT& box) const {
        POINT corners[2]{{box.left, box.top}, {box.right, box.bottom}};
        if (!LPtoDP(dc, corners, 2)) return;
        RECT pixels{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
        InflateRect(&pixels, 2, 2);
        UnionRect(&app.animation.damage, &app.animation.damage, &pixels);
    }
    void fill(RECT rect, COLORREF color) const {
        if (!visible(rect)) return;
        const auto brush = CreateSolidBrush(surfaceTone(color));
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
    void gradient(RECT box, COLORREF top, COLORREF bottom, BYTE opacity = 255) const {
        if (!visible(box)) return;
        Gdiplus::Graphics g(dc);
        setup(g);
        const auto r = rectf(box);
        if (r.Width <= 0 || r.Height <= 0) return;
        Gdiplus::LinearGradientBrush fill(r, tint(surfaceTone(top), opacity), tint(surfaceTone(bottom), opacity), Gdiplus::LinearGradientModeVertical);
        g.FillRectangle(&fill, r);
    }
    void surface(RECT box, COLORREF top, COLORREF bottom, COLORREF edge = border, float radius = 15,
                 BYTE opacity = 255, bool literal = false) const {
        if (!visible(box)) return;
        Gdiplus::Graphics g(dc);
        setup(g);
        auto r = rectf(box);
        r.Inflate(-.5f, -.5f);
        if (r.Width <= 0 || r.Height <= 0) return;
        Gdiplus::GraphicsPath path;
        capsule(path, r, radius);
        Gdiplus::LinearGradientBrush fill(r, tint(literal ? top : surfaceTone(top), opacity),
            tint(literal ? bottom : surfaceTone(bottom), opacity), 95.0f);
        g.FillPath(&fill, &path);
        Gdiplus::LinearGradientBrush shine(r, tint(edge, lightTheme ? 73 : 235), tint(edge, lightTheme ? 29 : 120), 115.0f);
        Gdiplus::Pen rim(&shine, 1);
        g.DrawPath(&rim, &path);
    }
    void round(RECT box, COLORREF fill, COLORREF edge, float radius = 10) const { surface(box, fill, fill, edge, radius); }
    void glow(RECT box, COLORREF color, BYTE opacity, const RECT* clip = nullptr, float radius = 19) const {
        if (!visible(clip ? *clip : box)) return;
        Gdiplus::Graphics g(dc);
        setup(g);
        if (clip) {
            Gdiplus::GraphicsPath clipping;
            auto r = rectf(*clip);
            r.Inflate(-1, -1);
            capsule(clipping, r, radius);
            g.SetClip(&clipping);
        }
        Gdiplus::GraphicsPath ellipse;
        ellipse.AddEllipse(rectf(box));
        Gdiplus::PathGradientBrush fill(&ellipse);
        fill.SetCenterColor(tint(color, opacity));
        auto edge = tint(color, 0);
        int n = 1;
        fill.SetSurroundColors(&edge, &n);
        g.FillPath(&fill, &ellipse);
    }
    void dot(float x, float y, float radius, COLORREF color) const {
        Gdiplus::Graphics g(dc);
        setup(g);
        Gdiplus::SolidBrush brush(tint(foregroundTone(color)));
        g.FillEllipse(&brush, x - radius, y - radius, radius * 2, radius * 2);
    }
    void arc(float x, float y, float diameter, float angle, float sweep, COLORREF color) const {
        Gdiplus::Graphics g(dc);
        setup(g);
        Gdiplus::Pen pen(tint(foregroundTone(color)), 1.75f);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&pen, x, y, diameter, diameter, angle, sweep);
    }
    void line(int x, int y, int x2, int y2, COLORREF color) const {
        const auto pen = CreatePen(PS_SOLID, 1, surfaceTone(color));
        const auto old = SelectObject(dc, pen);
        MoveToEx(dc, x, y, nullptr);
        LineTo(dc, x2, y2);
        SelectObject(dc, old);
        DeleteObject(pen);
    }
    void text(const W& s, RECT box, int size = 14, COLORREF color = ink, int weight = FW_NORMAL,
              UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, bool numeric = false, bool literal = false) {
        if (!visible(box)) return;
        struct Fonts {
            std::map<int, HFONT> entries;
            ~Fonts() { for (const auto& [key, font] : entries) if (font) DeleteObject(font); }
        };
        static Fonts fonts;
        const int key = size * 1000 + weight + (numeric ? 100000 : 0);
        auto [font, inserted] = fonts.entries.try_emplace(key, nullptr);
        if (inserted)
            font->second = CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, numeric ? L"Consolas" : L"Segoe UI");
        if (font->second) SelectObject(dc, font->second);
        SetTextColor(dc, literal ? color : foregroundTone(color));
        DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &box, format | DT_NOPREFIX);
    }
    void glyph(Glyph glyph, int x, int y, COLORREF color, float size = 18, float rotation = 0, bool literal = false) const {
        if (glyph == Glyph::none) return;
        const int edge = static_cast<int>(std::ceil(size));
        if (!visible({x - 2, y - 2, x + edge + 2, y + edge + 2})) return;
        using Gdiplus::PointF;
        Gdiplus::Graphics g(dc);
        setup(g);
        g.TranslateTransform(static_cast<float>(x), static_cast<float>(y));
        g.ScaleTransform(size / 24, size / 24);
        if (rotation != 0) {
            g.TranslateTransform(12, 12);
            g.RotateTransform(rotation);
            g.TranslateTransform(-12, -12);
        }
        Gdiplus::Pen pen(tint(literal ? color : foregroundTone(color)), 1.65f);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        auto path = [&](std::initializer_list<PointF> p) { g.DrawLines(&pen, p.begin(), static_cast<int>(p.size())); };
        auto box = [&](float left, float top, float w, float h, float r = 2) {
            Gdiplus::GraphicsPath shape;
            capsule(shape, {left, top, w, h}, r);
            g.DrawPath(&pen, &shape);
        };
        switch (glyph) {
        case Glyph::mark: path({{2,18},{9,5},{13,14},{17,5},{22,5}}); break;
        case Glyph::dashboard:
            box(3,3,7,7); box(14,3,7,7); box(3,14,7,7); box(14,14,7,7); break;
        case Glyph::sliders:
            path({{3,6},{8,6}}); path({{12,6},{21,6}});
            path({{3,12},{13,12}}); path({{17,12},{21,12}});
            path({{3,18},{6,18}}); path({{10,18},{21,18}});
            g.DrawEllipse(&pen,8,4,4,4); g.DrawEllipse(&pen,13,10,4,4); g.DrawEllipse(&pen,6,16,4,4); break;
        case Glyph::gamepad:
            box(2,6,20,12,5); path({{5,12},{11,12}}); path({{8,9},{8,15}});
            g.DrawEllipse(&pen,15.0f,9.0f,1.5f,1.5f); g.DrawEllipse(&pen,18.0f,12.0f,1.5f,1.5f); break;
        case Glyph::pulse: path({{2,12},{6,12},{9,5},{13,19},{16,9},{18,12},{22,12}}); break;
        case Glyph::shield: path({{12,2},{20,6},{19,14},{16,18},{12,21},{8,18},{5,14},{4,6},{12,2}}); path({{8,11},{11,14},{16,8}}); break;
        case Glyph::bolt: path({{13,2},{4,13},{11,13},{10,22},{20,10},{13,10},{13,2}}); break;
        case Glyph::undo: g.DrawArc(&pen, 4, 5, 16, 15, 205.0f, 278.0f); path({{4,4},{4,11},{11,11}}); break;
        case Glyph::arrow: path({{4,12},{20,12},{14,6}}); path({{20,12},{14,18}}); break;
        case Glyph::down: path({{6,9},{12,15},{18,9}}); break;
        case Glyph::search: g.DrawEllipse(&pen, 4, 4, 11, 11); path({{13,13},{20,20}}); break;
        case Glyph::cpu:
            box(5,5,14,14); box(9,9,6,6,1);
            for (float i : {8.0f, 12.0f, 16.0f}) {
                g.DrawLine(&pen,i,2.0f,i,5.0f); g.DrawLine(&pen,i,19.0f,i,22.0f);
                g.DrawLine(&pen,2.0f,i,5.0f,i); g.DrawLine(&pen,19.0f,i,22.0f,i);
            }
            break;
        case Glyph::gpu: box(2,4,20,13); path({{12,17},{12,21},{7,21},{17,21}}); break;
        case Glyph::memory:
            box(2,6,20,11); box(6,9,4,5,1); box(13,9,4,5,1);
            for (float i : {6.0f, 10.0f, 14.0f, 18.0f}) g.DrawLine(&pen,i,17.0f,i,20.0f);
            break;
        case Glyph::network: g.DrawArc(&pen, 1,7,22,16,221.0f,98.0f); g.DrawArc(&pen, 5,11,14,11,220.0f,100.0f);
            g.DrawArc(&pen, 9,15,6,6,220.0f,100.0f); break;
        case Glyph::disk: box(3,5,18,14,3); path({{3,14},{21,14}}); path({{16,17},{18,17}}); break;
        case Glyph::mouse: box(6,3,12,18,6); path({{12,4},{12,10}}); break;
        case Glyph::eye: g.DrawArc(&pen,2,7,20,11,0.0f,180.0f); g.DrawArc(&pen,2,6,20,11,180.0f,180.0f); g.DrawEllipse(&pen,9,9,6,6); break;
        case Glyph::copy: box(8,8,12,13); path({{15,4},{4,4},{4,16}}); break;
        case Glyph::check: path({{5,12},{10,17},{19,7}}); break;
        case Glyph::minimize: path({{5,13},{19,13}}); break;
        case Glyph::maximize: box(6,6,12,12,2); break;
        case Glyph::restoreWindow: box(5,9,10,10,1.5f); path({{9,6},{18,6},{18,15}}); break;
        case Glyph::close: path({{6,6},{18,18}}); path({{6,18},{18,6}}); break;
        case Glyph::none: break;
        }
    }
};

int physical(int value) { return MulDiv(value, app.dpi, 96); }
int logical(int value) { return MulDiv(value, 96, app.dpi); }
void redraw() { if (app.window) InvalidateRect(app.window, nullptr, FALSE); }
void putStatus(W text, bool error = false) { app.status = std::move(text); app.statusError = error; redraw(); }
int state(const W& id) {
    if (id == L"foreground") return app.foreground ? 1 : 0;
    if (id == L"game-qos") return app.gameQos ? 1 : 0;
    if (id == L"timer") return app.timer ? 1 : 0;
    const auto entry = app.states.find(id);
    return entry == app.states.end() ? 0 : entry->second;
}
int activeCount() {
    int number = 0;
    for (const auto& item : app.catalog)
        if (!item.action && state(item.id) == 1) ++number;
    return number;
}
void hit(RECT box, const W& id) { app.hits.push_back({box, id}); }
bool hovering(RECT box) { return PtInRect(&box, app.pointer); }
COLORREF mix(COLORREF a, COLORREF b, double weight) {
    const auto component = [weight](int from, int to) { return static_cast<int>(std::lround(from + (to - from) * weight)); };
    return RGB(component(GetRValue(a), GetRValue(b)), component(GetGValue(a), GetGValue(b)),
        component(GetBValue(a), GetBValue(b)));
}
double hoverLevel(const W& action, bool hovered) {
    return app.animation.sample(L"hover/" + action, hovered ? 1 : 0, hovered ? 145 : 185, 0);
}
double pressLevel(const W& action, bool hovered) {
    return app.animation.sample(L"press/" + action, hovered && app.animation.pressed == action ? 1 : 0, 100, 0);
}
bool movingPage() {
    return app.animation.enabled && app.animation.page.running(motion::Clock::now());
}
enum class ButtonStyle { secondary, primary, selected, plain };

void button(Painter& p, RECT box, const W& title, const W& action, ButtonStyle style = ButtonStyle::secondary,
            bool enabled = true, Glyph glyph = Glyph::none) {
    const RECT hitBox = box;
    const bool hover = enabled && hovering(box), primary = style == ButtonStyle::primary;
    const double light = hoverLevel(action, hover), pressed = pressLevel(action, hover);
    if (light != (hover ? 1 : 0) || pressed != (hover && app.animation.pressed == action ? 1 : 0))
        p.animateRegion(hitBox);
    if (pressed > .55) OffsetRect(&box, 0, 1);
    COLORREF text = enabled ? ink : dim;
    const bool lightPrimary = lightTheme && enabled && primary;
    if (!enabled) p.round(box, RGB(24, 26, 43), RGB(44, 47, 68), 10);
    else if (lightPrimary) {
        p.surface(box, mix(RGB(70, 77, 218), RGB(82, 89, 230), light),
            mix(RGB(51, 56, 176), RGB(45, 48, 153), pressed), RGB(112, 121, 244), 10, 255, true);
        text = RGB(255, 255, 255);
    }
    else if (primary) {
        const auto top = mix(mix(RGB(141, 154, 255), RGB(174, 185, 255), light), RGB(120, 124, 225), pressed);
        const auto bottom = mix(mix(RGB(111, 112, 238), RGB(141, 147, 253), light), RGB(91, 93, 198), pressed);
        p.surface(box, top, bottom, mix(RGB(167, 172, 255), RGB(210, 220, 255), light), 10);
        text = RGB(14, 17, 44);
    } else if (style == ButtonStyle::selected) {
        p.surface(box, mix(RGB(45, 53, 105), RGB(67, 76, 142), light), mix(RGB(30, 36, 76), RGB(22, 27, 63), pressed),
            mix(RGB(91, 102, 167), RGB(132, 145, 225), light), 10);
        text = accent;
    } else if (style != ButtonStyle::plain || light > .01) {
        p.surface(box, mix(RGB(37, 41, 64), RGB(62, 69, 109), light),
            mix(RGB(25, 28, 48), RGB(21, 24, 44), pressed), mix(border, RGB(116, 129, 188), light),
            10, style == ButtonStyle::plain ? static_cast<BYTE>(255 * light) : 255);
    }
    if (glyph != Glyph::none) {
        p.glyph(glyph, box.left + 10, (box.top + box.bottom) / 2 - 8, text, 16, 0, lightPrimary);
        box.left += 22;
    }
    p.text(title, box, 13, text, FW_SEMIBOLD, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, false, lightPrimary);
    if (enabled) hit(hitBox, action);
}

struct Layout { int x, end; };
Layout contentWidth(int w) {
    const int margin = 22, room = w - railWidth - margin * 2;
    const int width = std::min(room, 1280);
    const int start = railWidth + margin + (room - width) / 2;
    return {start, start + width};
}
int categoryWidth(Layout l) { return l.end - l.x >= 910 ? 220 : 182; }
RECT searchBox(Layout l) {
    const int x = l.x + categoryWidth(l) + 14;
    return {x, 91, l.end - 121, 131};
}

W percent(double value) {
    return value < 0 ? L"—" : std::to_wstring(static_cast<int>(std::round(value))) + L"%";
}
W gib(double n) { std::wostringstream s; s << std::fixed << std::setprecision(1) << n; return s.str(); }

void chart(Painter& p, const Metric& metric, RECT box, COLORREF color) {
    if (!p.visible(box)) return;
    const auto r = rectf(box);
    Gdiplus::Graphics g(p.dc);
    p.setup(g);
    Gdiplus::Pen guide(tint(RGB(112, 119, 152), 54), 1);
    for (int i = 0; i < 3; ++i) {
        const float y = r.Y + r.Height * i / 2;
        g.DrawLine(&guide, r.X, y, r.GetRight(), y);
    }
    const float step = r.Width / 39.0f;
    Gdiplus::Pen stroke(tint(color), 1.7f);
    stroke.SetLineJoin(Gdiplus::LineJoinRound);
    std::vector<Gdiplus::PointF> line;
    auto drawRun = [&] {
        if (line.size() >= 2) {
            Gdiplus::GraphicsPath area;
            area.AddLines(line.data(), static_cast<int>(line.size()));
            area.AddLine(line.back(), {line.back().X, r.GetBottom()});
            area.AddLine(line.back().X, r.GetBottom(), line.front().X, r.GetBottom());
            area.CloseFigure();
            Gdiplus::LinearGradientBrush fill(r, tint(color, 54), tint(color, 5), Gdiplus::LinearGradientModeVertical);
            g.FillPath(&fill, &area);
            g.DrawLines(&stroke, line.data(), static_cast<int>(line.size()));
        }
        line.clear();
    };
    for (size_t i = 0; i < metric.samples.size(); ++i) {
        const auto value = metric.samples[i];
        const float x = r.GetRight() - step * static_cast<float>(metric.samples.size() - i - 1);
        if (value < 0) drawRun();
        else line.emplace_back(x, r.GetBottom() - 2 - static_cast<float>(value / 100) * (r.Height - 4));
    }
    if (!line.empty()) {
        const auto point = line.back();
        drawRun();
        Gdiplus::SolidBrush active(tint(color));
        g.FillEllipse(&active, point.X - 2.5f, point.Y - 2.5f, 5.0f, 5.0f);
    }
}
void meter(Painter& p, RECT box, Glyph glyph, const W& name, const W& detail, const Metric& metric, COLORREF color) {
    p.surface(box, RGB(25, 34, 65), RGB(17, 24, 47), border, 16);
    const int x = box.left + 12, end = box.right - 12, y = box.top;
    p.glyph(glyph, x, y + 13, color, 17);
    p.text(name, {x + 24, y + 10, end, y + 33}, 12, quiet, FW_SEMIBOLD);
    p.text(percent(metric.value), {x, y + 33, end, y + 73}, 33, ink, FW_BOLD, DT_SINGLELINE | DT_VCENTER, true);
    p.text(detail, {x, y + 74, end, y + 92}, 11, dim);
    chart(p, metric, {x + 1, y + 100, end - 1, box.bottom - 12}, color);
}

void artwork(Painter& p, RECT box, bool hero, bool warm = false) {
    if (!p.visible(box)) return;
    Gdiplus::Graphics g(p.dc);
    p.setup(g);
    const auto r = rectf(box);
    Gdiplus::GraphicsPath clip;
    auto interior = r;
    interior.Inflate(-1.2f, -1.2f);
    capsule(clip, interior, 18);
    g.SetClip(&clip);
    const float cx = r.GetRight() - r.Width * (hero ? .225f : .235f), cy = r.Y + r.Height * .44f;
    const float span = std::min(r.Width * .29f, 225.0f);
    const COLORREF hue = warm ? amber : hero ? RGB(164, 152, 255) : RGB(178, 149, 255);
    if (hero) {
        for (int row = 0; row < 13; ++row) {
            const float y = r.Y + 10 + 13 * static_cast<float>(row);
            for (int col = 0; col < 32; ++col) {
                const float x = r.GetRight() - 11 - 13 * static_cast<float>(col);
                const float proximity = std::max(0.0f, 1.0f - std::abs(cx - x) / 260);
                Gdiplus::SolidBrush dots(tint(hue, static_cast<BYTE>(43 * proximity)));
                if (proximity > 0) g.FillEllipse(&dots, x, y, 1.25f, 1.25f);
            }
        }
    }
    if (warm) {
        for (int i = 0; i < 7; ++i) {
            const float dx = static_cast<float>(i) * 23;
            const float x = cx + dx - 56, y = r.Y - 26 + .15f * dx;
            const Gdiplus::PointF plane[]{{x, y}, {x + 42, y + 52}, {x + 6, y + 129}, {x - 40, y + 77}};
            Gdiplus::SolidBrush exposure(tint(hue, static_cast<BYTE>(10 + i * 6)));
            Gdiplus::Pen rim(tint(hue, static_cast<BYTE>(21 + i * 7)), .9f);
            g.FillPolygon(&exposure, plane, 4);
            g.DrawPolygon(&rim, plane, 4);
        }
        return;
    }
    if (!hero) {
        Gdiplus::Pen halo(tint(hue, 46), 1);
        for (int i = 0; i < 6; ++i) {
            const float offset = i * 13.0f;
            g.DrawEllipse(&halo, cx - 58 - offset, cy - 58 - offset, 116 + 2 * offset, 116 + 2 * offset);
        }
    }
    for (int band = 0; band < (hero ? 9 : 7); ++band) {
        using Gdiplus::PointF;
        std::array<PointF, 62> points{};
        const float lift = static_cast<float>(band);
        for (size_t i = 0; i < points.size(); ++i) {
            const float t = -.77f + 5.46f * static_cast<float>(i) / static_cast<float>(points.size() - 1);
            const float offset = (span * .94f - 7 * lift) * std::cos(t + .1f);
            points[i] = {cx + offset, cy + (hero ? 60.0f : 31.0f) * std::sin(t) - .33f * offset + lift * 4.0f};
        }
        const Gdiplus::RectF lighting(cx - span, r.Y, span * 2, r.Height);
        Gdiplus::LinearGradientBrush reflection(lighting, tint(warm ? amber : blue, 16), tint(hue, hero ? 190 : 131), 32.0f);
        Gdiplus::Pen strand(&reflection, band == 0 ? 2.1f : 1.0f);
        g.DrawLines(&strand, points.data(), static_cast<int>(points.size()));
    }
}

#include "workspace.inl"

#include "profiles.inl"

struct Navigation {
    const wchar_t* title;
    const wchar_t* label;
    const wchar_t* action;
    Glyph glyph;
};
const std::array<Navigation, 5> pages{{
    {L"Обзор системы", L"Обзор", L"nav-home", Glyph::dashboard},
    {L"Оптимизация", L"Твики", L"nav-tweaks", Glyph::sliders},
    {L"Игровые профили", L"Игры", L"nav-games", Glyph::gamepad},
    {L"Инструменты", L"Тесты", L"nav-tools", Glyph::pulse},
    {L"Восстановление", L"Откат", L"nav-recovery", Glyph::undo}
}};

void cpuDial(Painter& p, int x, int y) {
    Gdiplus::Graphics g(p.dc);
    p.setup(g);
    const Gdiplus::RectF dial(static_cast<float>(x), static_cast<float>(y), 44.0f, 44.0f);
    Gdiplus::Pen track(tint(RGB(48, 62, 101)), 2.5f);
    g.DrawEllipse(&track, dial);
    if (app.cpu.value >= 0) {
        const double shown = app.animation.update(app.animation.cpu, app.cpu.value, 310);
        if (app.animation.cpu.running(app.animation.now)) p.animateRegion({x - 3, y - 3, x + 47, y + 47});
        Gdiplus::Pen stroke(tint(app.cpu.value > 80 ? amber : mint), 2.7f);
        stroke.SetStartCap(Gdiplus::LineCapRound);
        stroke.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&stroke, dial, -90, static_cast<float>(std::clamp(shown * 3.6, 1.0, 360.0)));
    }
}

void navigation(Painter& p, int h) {
    const RECT rail{10, 12, railWidth - 5, h - 13};
    p.surface(rail, RGB(17, 24, 47), RGB(13, 19, 39), RGB(51, 64, 109), 18);
    const RECT logo{22, 25, 64, 67};
    p.surface(logo, RGB(213, 210, 255), RGB(132, 138, 250), RGB(194, 199, 255), 12);
    p.glyph(Glyph::mark, 30, 33, RGB(37, 33, 89), 25);
    hit(logo, L"nav-home");
    p.line(21, 84, 64, 84, border);
    const double position = app.animation.update(app.animation.rail, static_cast<int>(app.page), 235);
    if (app.animation.rail.running(app.animation.now)) p.animateRegion({15, 97, 72, 99 + static_cast<int>(pages.size()) * 56});
    const int selectionY = 99 + static_cast<int>(std::lround(position * 56));
    p.surface({17, selectionY, 69, selectionY + 48}, RGB(55, 70, 144), RGB(37, 50, 109), RGB(98, 121, 203), 11);
    for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
        const auto& page = pages[i];
        const int y = 99 + 56 * i;
        const RECT box{17, y, 69, y + 48};
        const double selected = std::max(0.0, 1 - std::abs(i - position));
        const double light = hoverLevel(L"rail/" + W(page.action), hovering(box));
        if (light != (hovering(box) ? 1 : 0)) p.animateRegion(box);
        if (light > .02)
            p.surface(box, RGB(67, 83, 149), RGB(43, 56, 103), RGB(110, 130, 200), 11, static_cast<BYTE>(108 * light));
        p.glyph(page.glyph, 33, y + 5, mix(quiet, RGB(231, 235, 255), selected), 20);
        p.text(page.label, {18, y + 25, 68, y + 44}, 10, mix(dim, ink, selected), FW_SEMIBOLD,
            DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        hit(box, page.action);
    }
    const int y = h - 94;
    cpuDial(p, 21, y);
    p.text(percent(app.cpu.value), {20, y + 1, 66, y + 45}, 13, ink, FW_SEMIBOLD,
        DT_SINGLELINE | DT_VCENTER | DT_CENTER, true);
    p.text(L"CPU", {20, y + 48, 66, h - 18}, 10, dim, FW_SEMIBOLD, DT_SINGLELINE | DT_CENTER);
}

void backdrop(Painter& p, int w, int h) {
    p.fill({0, 0, w, h}, background);
    if (lightTheme) {
        p.gradient({0, 0, w, h}, RGB(15, 22, 49), RGB(37, 52, 84));
        p.glow({140, -410, w + 270, h + 67}, RGB(124, 158, 241), 61);
        p.glow({-350, 260, 710, h + 415}, RGB(171, 157, 245), 90);
    } else {
        p.gradient({0, 0, w, h}, RGB(17, 20, 33), RGB(9, 11, 18));
        p.glow({140, -410, w + 270, h + 67}, RGB(59, 76, 149), 50);
        p.glow({-350, 260, 710, h + 415}, RGB(76, 56, 153), 51);
    }
}
void render(HDC dc, int w, int h, bool cachedBackground) {
    app.width = w;
    app.height = h;
    app.hits.clear();
    app.scrollTrack = app.scrollThumb = {};
    Painter p(dc);
    if (!cachedBackground) backdrop(p, w, h);
    navigation(p, h);

    const auto layout = contentWidth(w);
    const auto [x, end] = layout;
    const int page = static_cast<int>(app.page);
    p.text(pages[page].title, {x, 15, end - 414, 65}, 27, ink, FW_SEMIBOLD);
    const RECT access{end - 384, 25, end - 243, 62};
    if (app.elevated) {
        p.round(access, RGB(28, 55, 68), RGB(57, 94, 112), 10);
        p.glyph(Glyph::shield, end - 374, 35, mint, 17);
        p.text(L"Администратор", {end - 348, 25, end - 249, 62}, 12, mint, FW_SEMIBOLD);
    } else button(p, access, L"Права админа", L"elevate", ButtonStyle::plain, !app.busy, Glyph::shield);
    button(p, {end - 230, 24, end - 120, 62}, L"Restore All", L"restore", ButtonStyle::secondary, !app.busy, Glyph::undo);
    button(p, {end - 109, 24, end, 62}, L"Apply All", L"all", ButtonStyle::primary, !app.busy, Glyph::bolt);
    p.line(x, headerHeight, end, headerHeight, border);

    const bool moving = app.animation.enabled && app.animation.page.running(app.animation.now);
    const auto fixedHits = app.hits.size();
    switch (app.page) {
    case Page::dashboard: dashboard(p, layout, 91); break;
    case Page::games: gameCards(p, layout, 91); break;
    case Page::tweaks: list(p, layout, false); break;
    case Page::tools: list(p, layout, true); break;
    case Page::recovery: recovery(p, layout, 91); break;
    }
    if (moving) {
        app.animation.frameActive = true;
        app.hits.resize(fixedHits);
        app.scrollTrack = app.scrollThumb = {};
    }
    p.line(x, h - statusHeight, end, h - statusHeight, border);
    if (app.busy && app.animation.enabled) {
        p.animateRegion({x - 2, h - statusHeight + 4, x + 14, h - 4});
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(app.animation.now.time_since_epoch()).count();
        p.arc(static_cast<float>(x), static_cast<float>(h - statusHeight / 2 - 5), 10,
            static_cast<float>(ms % 1250) * 360.0f / 1250.0f, 272, accent);
    } else {
        p.dot(static_cast<float>(x + 4), static_cast<float>(h - statusHeight / 2), 3,
            app.busy ? accent : app.statusError ? amber : mint);
    }
    p.text(app.busy ? L"Выполняется операция…" : app.status,
        {x + 15, h - statusHeight, end, h}, 12, app.statusError ? amber : quiet);
    if (app.focus >= 0 && app.focus < static_cast<int>(app.hits.size()) && GetFocus() == app.window) {
        auto box = app.hits[app.focus].box;
        InflateRect(&box, 2, 2);
        DrawFocusRect(dc, &box);
    }
}

constexpr std::array<const wchar_t*, 3> captionActions{L"window-min", L"window-max", L"window-close"};
RECT captionButton(int width, int index) {
    const int x = width - 8 - (3 - index) * 43;
    return {x, 6, x + 38, captionHeight - 3};
}
void titleBar(HDC dc, int w, bool maximized) {
    Painter p(dc);
    p.gradient({0, 0, w, captionHeight}, RGB(23, 33, 67), RGB(16, 24, 51));
    p.line(0, captionHeight - 1, w, captionHeight - 1, RGB(42, 55, 97));
    p.surface({12, 7, 34, 28}, RGB(179, 185, 255), RGB(98, 116, 228), RGB(174, 188, 255), 6);
    p.glyph(Glyph::mark, 15, 10, RGB(25, 28, 65), 16);
    p.text(appName, {42, 3, w - 262, 33}, 13, ink, FW_SEMIBOLD);
    RECT theme{w - 248, 6, w - 144, captionHeight - 3};
    const RECT themeHit{theme.left, theme.top - captionHeight, theme.right, theme.bottom - captionHeight};
    p.round(theme, hovering(themeHit) ? lightSurface : panel, border, 8);
    p.glyph(lightTheme ? Glyph::eye : Glyph::bolt, theme.left + 8, theme.top + 6, accent, 15);
    p.text(lightTheme ? L"Светлая" : L"Тёмная", {theme.left + 29, theme.top, theme.right - 6, theme.bottom}, 12, quiet, FW_SEMIBOLD);
    hit(themeHit, L"theme");
    for (int i = 0; i < 3; ++i) {
        RECT box = captionButton(w, i);
        RECT target = box;
        OffsetRect(&target, 0, -captionHeight);
        const W action = captionActions[i];
        const double light = hoverLevel(action, hovering(target));
        const double pressed = pressLevel(action, hovering(target));
        if (light != (hovering(target) ? 1 : 0) ||
                pressed != (hovering(target) && app.animation.pressed == action ? 1 : 0)) p.animateRegion(box);
        const bool closing = i == 2;
        const auto active = closing ? RGB(177, 63, 100) : RGB(66, 91, 162);
        const auto resting = closing ? RGB(41, 30, 61) : RGB(31, 43, 81);
        p.surface(box, mix(mix(resting, active, light), closing ? RGB(142, 40, 76) : RGB(43, 61, 116), pressed),
            mix(resting, closing ? RGB(113, 37, 76) : RGB(39, 53, 114), light),
            mix(RGB(50, 65, 109), closing ? RGB(243, 128, 161) : RGB(136, 163, 243), light), 8);
        const auto icon = i == 0 ? Glyph::minimize : closing ? Glyph::close : maximized ? Glyph::restoreWindow : Glyph::maximize;
        p.glyph(icon, box.left + 10, box.top + 4 + (pressed > .55 ? 1 : 0), mix(quiet, ink, light), 18);
        if (GetFocus() == app.window && app.focus == static_cast<int>(app.hits.size())) {
            InflateRect(&box, -1, -1);
            DrawFocusRect(dc, &box);
        }
        hit(target, action);
    }
}

void renderWindow(HDC dc, int width, int height, bool maximized, bool cachedBackground = false) {
    app.animation.frameActive = false;
    app.animation.damage = {};
    const int view = SaveDC(dc);
    if (view && height > captionHeight) {
        OffsetViewportOrgEx(dc, 0, physical(captionHeight), nullptr);
        render(dc, width, height - captionHeight, cachedBackground);
    }
    if (view) RestoreDC(dc, view);
    titleBar(dc, width, maximized);
}

