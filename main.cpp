#include "engine.hpp"
#include "motion.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <mmsystem.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <thread>

namespace {
using namespace fp;
constexpr UINT resultMessage = WM_APP + 10;
constexpr UINT_PTR metricsTimer = 1, motionTimer = 2;
constexpr int captionHeight = 35;
constexpr DWORD mainWindowStyle = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
constexpr DWORD mainWindowExStyle = WS_EX_APPWINDOW;
constexpr auto ink = RGB(244, 244, 255), quiet = RGB(187, 191, 217), dim = RGB(134, 143, 177);
constexpr auto background = RGB(12, 16, 31), sidebar = RGB(13, 17, 34), panel = RGB(21, 29, 53);
constexpr auto border = RGB(48, 60, 99), accent = RGB(160, 163, 255);
constexpr auto blue = RGB(123, 181, 255), mint = RGB(106, 226, 191), amber = RGB(255, 180, 117);
constexpr wchar_t appName[] = L"Light Tweeker";
constexpr wchar_t appearanceKey[] = L"Software\\Light Tweeker\\Appearance";
bool lightTheme = false;

enum class Page { dashboard, tweaks, games, tools, recovery };
struct ProfileChoice {
    GamePreset preset = GamePreset::clarity;
    bool nvidiaMaximum = false;
    unsigned fpsLimit = 0;
};
struct Result {
    W status, report;
    bool error = false;
    std::map<W, int> states;
    std::map<W, GameConfig> games;
    std::vector<W> snapshots;
    std::vector<W> applied;
    bool nvidia = false;
};
struct Hit { RECT box; W action; };
struct Metric { double value = -1; std::deque<double> samples; };
struct App {
    HWND window = nullptr, search = nullptr;
    HBRUSH editBrush = nullptr;
    HFONT editFont = nullptr;
    int dpi = 96, width = 0, height = 0, scroll = 0, scrollLimit = 0, focus = -1;
    RECT scrollTrack{}, scrollThumb{};
    int scrollDrag = -1;
    POINT pointer{-1, -1};
    bool busy = false, elevated = false, timer = false, foreground = false, gameQos = false, nvidia = false;
    HANDLE process = nullptr, mutex = nullptr;
    DWORD pid = 0, originalPriority = 0;
    std::optional<PROCESS_POWER_THROTTLING_STATE> originalPower;
    Page page = Page::dashboard;
    W status = L"Готово", query;
    bool statusError = false, activeOnly = false, rendererChosen = false;
    FortniteRenderer fortRenderer = FortniteRenderer::performance;
    std::map<W, ProfileChoice> profileChoices{{L"fortnite", {}}, {L"cs2", {}}};
    W category, expandedItem;
    std::vector<Hit> hits;
    std::vector<Item> catalog = items();
    std::map<W, int> states;
    std::map<W, bool> pending;
    std::map<W, GameConfig> games;
    std::vector<W> snapshots;
    Metric cpu, gpu, memory;
    double used = 0, total = 0;
    PDH_HQUERY gpuQuery = nullptr;
    PDH_HCOUNTER gpuCounter = nullptr;
    ULONGLONG lastIdle = 0, lastTotal = 0;
    motion::State animation;
} app;

#include "interface.inl"

void applyCustomFrame(HWND window) {
    const auto installed = GetWindowLongPtrW(window, GWL_STYLE);
    SetWindowLongPtrW(window, GWL_STYLE, installed & ~static_cast<LONG_PTR>(WS_CAPTION));
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void sample(Metric& metric, double value) {
    metric.value = value < 0 ? -1 : std::clamp(value, 0.0, 100.0);
    metric.samples.push_back(metric.value);
    if (metric.samples.size() > 40) metric.samples.pop_front();
}
ULONGLONG time64(FILETIME t) { return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime; }
void metrics() {
    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const auto nowIdle = time64(idle), nowTotal = time64(kernel) + time64(user);
        sample(app.cpu, app.lastTotal && nowTotal > app.lastTotal
            ? 100 * (1.0 - static_cast<double>(nowIdle - app.lastIdle) / (nowTotal - app.lastTotal)) : -1);
        app.lastIdle = nowIdle;
        app.lastTotal = nowTotal;
    }
    MEMORYSTATUSEX mem{sizeof mem};
    if (GlobalMemoryStatusEx(&mem)) {
        app.total = static_cast<double>(mem.ullTotalPhys) / (1024 * 1024 * 1024);
        app.used = static_cast<double>(mem.ullTotalPhys - mem.ullAvailPhys) / (1024 * 1024 * 1024);
        sample(app.memory, mem.dwMemoryLoad);
    }
    if (app.gpuCounter && PdhCollectQueryData(app.gpuQuery) == ERROR_SUCCESS) {
        DWORD bytes = 0, count = 0;
        const auto status = PdhGetFormattedCounterArrayW(app.gpuCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr);
        if (status == PDH_MORE_DATA && bytes && bytes < 2 * 1024 * 1024) {
            Bytes buffer(bytes);
            auto values = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
            if (PdhGetFormattedCounterArrayW(app.gpuCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, values) == ERROR_SUCCESS) {
                std::map<W, double> engines;
                for (DWORD i = 0; i < count; ++i) {
                    const auto& v = values[i].FmtValue;
                    if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) continue;
                    W name = values[i].szName;
                    const auto at = name.find(L"luid_");
                    if (at != W::npos) engines[name.substr(at)] += v.doubleValue;
                }
                double load = engines.empty() ? -1 : 0;
                for (const auto& [name, value] : engines) load = std::max(load, value);
                sample(app.gpu, load);
            }
        }
    }
}

void restoreProcess() {
    if (app.process) {
        if (app.originalPriority && GetPriorityClass(app.process) == ABOVE_NORMAL_PRIORITY_CLASS)
            SetPriorityClass(app.process, app.originalPriority);
        if (app.originalPower) {
            const DWORD mask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
            PROCESS_POWER_THROTTLING_STATE current{PROCESS_POWER_THROTTLING_CURRENT_VERSION, 0, 0};
            if (GetProcessInformation(app.process, ProcessPowerThrottling, &current, sizeof current) &&
                (current.ControlMask & mask) && !(current.StateMask & mask)) {
                current.ControlMask = (current.ControlMask & ~mask) | (app.originalPower->ControlMask & mask);
                current.StateMask = (current.StateMask & ~mask) | (app.originalPower->StateMask & mask);
                SetProcessInformation(app.process, ProcessPowerThrottling, &current, sizeof current);
            }
        }
        CloseHandle(app.process);
    }
    app.process = nullptr;
    app.originalPriority = 0;
    app.originalPower.reset();
    app.pid = 0;
}
W foregroundGame(DWORD pid, HANDLE process) {
    wchar_t exe[MAX_PATH * 4]{};
    DWORD size = static_cast<DWORD>(std::size(exe));
    if (!QueryFullProcessImageNameW(process, 0, exe, &size)) return {};
    const auto path = fs::path(W(exe, size));
    if (pid == GetCurrentProcessId()) return {};
    return gameName(path.filename().wstring());
}
void updateGamePriority(DWORD pid) {
    if (!app.foreground && !app.gameQos) return;
    if (pid == app.pid) return;
    restoreProcess();
    app.pid = pid;
    if (!pid) return;
    const auto query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!query) return;
    const auto label = foregroundGame(pid, query);
    CloseHandle(query);
    if (!label.empty()) {
        const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_INFORMATION, FALSE, pid);
        if (!process || foregroundGame(pid, process).empty()) {
            if (process) CloseHandle(process);
            putStatus(L"Windows ограничивает изменение приоритета " + label + L".", true);
            return;
        }
        const auto priority = GetPriorityClass(process);
        if (app.foreground && (priority == NORMAL_PRIORITY_CLASS || priority == BELOW_NORMAL_PRIORITY_CLASS || priority == IDLE_PRIORITY_CLASS)) {
            if (SetPriorityClass(process, ABOVE_NORMAL_PRIORITY_CLASS)) {
                app.originalPriority = priority;
                putStatus(label + L" — Above Normal");
            } else putStatus(L"Не удалось повысить приоритет " + label + L".", true);
        }
        if (app.gameQos) {
            const DWORD mask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
            PROCESS_POWER_THROTTLING_STATE original{PROCESS_POWER_THROTTLING_CURRENT_VERSION, 0, 0};
            if (GetProcessInformation(process, ProcessPowerThrottling, &original, sizeof original)) {
                auto desired = original;
                desired.ControlMask |= mask;
                desired.StateMask &= ~mask;
                if (SetProcessInformation(process, ProcessPowerThrottling, &desired, sizeof desired)) {
                    app.originalPower = original;
                    putStatus(label + L" — High QoS");
                } else putStatus(L"Windows отклонила High QoS для " + label + L".", true);
            } else putStatus(L"Не удалось прочитать режим энергопотребления " + label + L".", true);
        }
        if (app.originalPriority || app.originalPower) app.process = process;
        else CloseHandle(process);
    }
}

void tickPriority() {
    if (!app.foreground && !app.gameQos) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    updateGamePriority(pid);
}

void runtimeOff() {
    if (app.timer) timeEndPeriod(1);
    app.timer = app.foreground = app.gameQos = false;
    restoreProcess();
}

#include "dialogs.inl"

W errorText(const std::exception& e) { return utf8(e.what()); }
void elevate() {
    try {
        wchar_t path[32768]{};
        if (!GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)))) fail(message(GetLastError()));
        W request;
        for (const auto& [id, enabled] : app.pending) request += id + (enabled ? L"=1," : L"=0,");
        W args = L"--page " + std::to_wstring(static_cast<int>(app.page));
        if (!request.empty()) args += L" --pending " + quote(request);
        launch(path, args, true);
        DestroyWindow(app.window);
    } catch (const Error& e) { putStatus(e.message, true); }
}
bool canEdit() {
    if (app.elevated) return true;
    if (yes(L"Для этой операции нужны права администратора. Перезапустить Light Tweeker с повышенными правами?")) elevate();
    return false;
}
void refresh(Result& result) {
    try { result.snapshots = journals(); } catch (...) {}
    for (const auto& item : app.catalog) {
        try {
            if (managed(item.id)) result.states[item.id] = journalState(item.id);
            else if (item.prepare && !item.confirm && item.id != L"power")
                result.states[item.id] = matches(item.prepare()) ? 3 : 0;
        } catch (...) {}
    }
    for (const auto id : {L"fortnite", L"cs2"}) {
        try { result.games[id] = game(id); } catch (...) {}
        try {
            const auto data = result.games.find(id);
            const auto config = W(id) == L"cs2" && data != result.games.end() && data->second.configs.size() == 1
                ? data->second.configs.front() : fs::path{};
            if (managed(id) && (W(id) != L"cs2" || (data != result.games.end() && !data->second.configs.empty())))
                result.states[id] = journalState(id, config);
            const W driver = W(id) + L"-nvidia";
            if (managed(driver)) result.states[driver] = journalState(driver);
        } catch (...) {}
    }
    result.nvidia = nvidiaAvailable();
}
void work(std::function<void(Result&)> task) {
    if (app.busy) return;
    app.busy = true;
    app.focus = -1;
    redraw();
    const HWND window = app.window;
    std::thread([window, task = std::move(task)] {
        auto result = std::make_unique<Result>();
        try { task(*result); }
        catch (const Error& e) { result->status = L"Операция завершилась с ошибкой."; result->report = e.message; result->error = true; }
        catch (const std::exception& e) { result->status = L"Операция завершилась с ошибкой."; result->report = errorText(e); result->error = true; }
        try { refresh(*result); } catch (...) {}
        if (PostMessageW(window, resultMessage, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
    }).detach();
}

const Item* findItem(const W& id) {
    const auto found = std::find_if(app.catalog.begin(), app.catalog.end(), [&](const auto& item) { return item.id == id; });
    return found == app.catalog.end() ? nullptr : &*found;
}
W applyItem(const Item& item) {
    auto edits = item.prepare();
    if (matches(edits)) return L"Настройка уже задана в Windows.";
    applyChanges(item.id, edits);
    return item.reboot ? L"Применено. Может потребоваться перезапуск." : L"Применено.";
}
bool runtimeTweak(const W& id) { return id == L"timer" || id == L"foreground" || id == L"game-qos"; }
void setRuntimeTweak(const W& id, bool enabled) {
    if (id == L"timer" && app.timer != enabled) {
        if (enabled && timeBeginPeriod(1) != TIMERR_NOERROR)
            fail(L"Устройство не поддерживает период таймера 1 мс.");
        if (!enabled && timeEndPeriod(1) != TIMERR_NOERROR)
            fail(L"Не удалось сбросить запрос таймера.");
        app.timer = enabled;
    } else if (id == L"foreground" || id == L"game-qos") {
        auto& active = id == L"foreground" ? app.foreground : app.gameQos;
        if (active == enabled) return;
        active = enabled;
        restoreProcess();
        tickPriority();
    }
}
void one(const W& id) {
    const auto item = findItem(id);
    if (!item) return;
    if (!item->action) {
        if (state(id) == 3) { putStatus(L"Этот параметр уже настроен в Windows."); return; }
        const bool active = state(id) != 0;
        const auto found = app.pending.find(id);
        const bool desired = !(found == app.pending.end() ? active : found->second);
        if (desired == active) app.pending.erase(id);
        else app.pending[id] = desired;
        putStatus(app.pending.empty() ? L"Нет ожидающих изменений." : L"Твики выбраны. Нажмите «Применить» внизу.");
        return;
    }
    if (item->elevated && !canEdit()) return;
    if (item->confirm && !yes(item->title + L"\r\n\r\n" + item->description + L"\r\n\r\nПродолжить?")) return;
    work([item](Result& result) {
        result.report = item->action();
        result.status = item->title + L" — завершено.";
    });
}

void applySelected() {
    if (app.pending.empty()) return;
    if (std::any_of(app.pending.begin(), app.pending.end(), [](const auto& entry) { return !runtimeTweak(entry.first); })
            && !canEdit()) return;
    bool boot = false;
    W confirmation;
    for (const auto& item : app.catalog) {
        const auto target = app.pending.find(item.id);
        if (item.confirm && target != app.pending.end() && target->second && state(item.id) == 0) {
            confirmation += item.title + L"\r\n";
            boot = boot || item.category == L"Загрузка";
        }
    }
    if (!confirmation.empty() && !yes(L"Применить выбранные настройки?\r\n\r\n" + confirmation +
            (boot ? L"\r\nПри включённом BitLocker может потребоваться ключ восстановления." : L""))) return;

    const auto selected = app.pending;
    Result runtime;
    for (const auto& [id, enabled] : selected) {
        if (!runtimeTweak(id)) continue;
        try {
            setRuntimeTweak(id, enabled);
            runtime.applied.push_back(id);
        } catch (const Error& error) {
            runtime.error = true;
            runtime.report += error.message + L"\r\n";
        }
    }
    work([selected, runtime = std::move(runtime)](Result& result) mutable {
        result = std::move(runtime);
        bool reboot = false;
        for (const auto& item : app.catalog) {
            const auto target = selected.find(item.id);
            if (!item.prepare || target == selected.end()) continue;
            try {
                const bool hasBackup = managed(item.id);
                if (target->second && !hasBackup) applyItem(item);
                if (!target->second && hasBackup) restore(item.id);
                result.applied.push_back(item.id);
                reboot = reboot || item.reboot;
            } catch (const Error& e) {
                result.report += item.title + L" — " + e.message + L"\r\n";
                result.error = true;
            } catch (const std::exception& e) {
                result.report += item.title + L" — " + errorText(e) + L"\r\n";
                result.error = true;
            }
        }
        result.status = L"Применено изменений: " + std::to_wstring(result.applied.size()) +
            (reboot ? L" · Может потребоваться перезапуск." : L".");
    });
}

void bulk(bool recommended) {
    if (!canEdit()) return;
    if (!recommended && !yes(L"Применить настройки из Apply All? Вручную запускаются BCD, настройка сетевого адаптера, обслуживание и профили игр.")) return;
    work([recommended](Result& result) {
        W notes;
        int appliedCount = 0, errors = 0;
        bool reboot = false;
        for (const auto& item : app.catalog) {
            if (!item.prepare || !(recommended ? item.recommended : item.bulk)) continue;
            try {
                if (managed(item.id)) continue;
                notes += item.title + L" — " + applyItem(item) + L"\r\n";
                if (managed(item.id)) { ++appliedCount; reboot = reboot || item.reboot; }
            } catch (const Error& e) { notes += item.title + L" — " + e.message + L"\r\n"; ++errors; }
            catch (const std::exception& e) { notes += item.title + L" — " + errorText(e) + L"\r\n"; ++errors; }
        }
        result.status = L"Изменено настроек: " + std::to_wstring(appliedCount) +
            (reboot ? L" · Некоторым нужен перезапуск." : L".");
        result.error = errors != 0;
        if (errors || !recommended) result.report = notes;
    });
}
bool isGameJournal(const W& id, const W& game) {
    return id == game || id == game + L"-nvidia";
}
void restoreEntry(const W& id) {
    if ((isGameJournal(id, L"fortnite") && running({L"fortniteclient-win64-shipping.exe",
            L"fortniteclient-win64-shipping_eac_eos.exe", L"fortniteclient-win64-shipping_be.exe"})) ||
        (isGameJournal(id, L"cs2") && running({L"cs2.exe"})))
        fail(L"Сначала закройте игру.");
    restore(id);
}
void restoreOne(const W& id) {
    if (std::find(app.snapshots.begin(), app.snapshots.end(), id) == app.snapshots.end()) return;
    if ((!isGameConfigJournal(id) || legacyGameJournal(id)) && !canEdit()) return;
    if (!yes(L"Восстановить сохранённые настройки для «" + snapshotTitle(id) + L"»?")) return;
    work([id](Result& result) {
        if (!managed(id)) fail(L"Запись больше не доступна. Обновите список.");
        restoreEntry(id);
        result.status = L"Восстановлено · " + snapshotTitle(id);
    });
}
void allRestore() {
    if (std::any_of(app.snapshots.begin(), app.snapshots.end(), [](const auto& id) {
            return !isGameConfigJournal(id) || legacyGameJournal(id);
        }) && !canEdit()) return;
    if (!yes(L"Восстановить все настройки и игровые профили, сохранённые Light Tweeker?")) return;
    runtimeOff();
    app.pending.clear();
    work([](Result& result) {
        int restored = 0, errors = 0;
        for (const auto& id : journals()) {
            try {
                restoreEntry(id);
                ++restored;
            } catch (const Error& e) { result.report += id + L" — " + e.message + L"\r\n"; ++errors; }
            catch (const std::exception& e) { result.report += id + L" — " + errorText(e) + L"\r\n"; ++errors; }
        }
        result.status = L"Восстановлено записей: " + std::to_wstring(restored) + L".";
        result.error = errors != 0;
    });
}

fs::path selectConfig(const GameConfig& game) {
    if (game.configs.empty()) return {};
    if (game.configs.size() == 1) return game.configs.front();
    wchar_t path[4096]{};
    const W root = game.configs.front().parent_path().wstring();
    OPENFILENAMEW picker{sizeof picker};
    picker.hwndOwner = app.window;
    picker.lpstrTitle = L"Выберите cs2_video.txt нужной учётной записи Steam";
    picker.lpstrFilter = L"Конфиг CS2\0cs2_video.txt\0\0";
    picker.lpstrInitialDir = root.c_str();
    picker.lpstrFile = path;
    picker.nMaxFile = static_cast<DWORD>(std::size(path));
    picker.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&picker)) return {};
    for (const auto& allowed : game.configs) {
        std::error_code code;
        if (fs::equivalent(allowed, path, code)) return allowed;
    }
    putStatus(L"Выберите cs2_video.txt из обнаруженной папки Steam userdata.", true);
    return {};
}

void profile(const W& command, const W& id) {
    const auto found = app.games.find(id);
    if (found == app.games.end()) return;
    const bool driverOnly = command == L"nv" || command == L"undo-nv";
    const bool undo = command == L"undo-game" || command == L"undo-nv";
    if (driverOnly && !app.elevated) {
        putStatus(L"Профиль NVIDIA меняется только в уже запущенном режиме администратора.", true);
        return;
    }
    GameConfig game;
    try { game = fp::game(id); }
    catch (const Error& e) { putStatus(e.message, true); return; }
    catch (const std::exception& e) { putStatus(errorText(e), true); return; }
    fs::path config;
    if (!driverOnly && (!undo || id == L"cs2")) {
        config = selectConfig(game);
        if (config.empty()) {
            if (game.configs.empty()) putStatus(L"Конфиг не найден. Запустите игру один раз и закройте её.", true);
            return;
        }
    }
    const auto selection = app.profileChoices.at(id);
    work([command, game, config, selection, undo, driverOnly, renderer = app.fortRenderer, driverAllowed = app.elevated](Result& result) {
        try {
            const W nv = game.id + L"-nvidia";
            if (running(game.id == L"fortnite" ? std::vector<W>{game.exe, L"fortniteclient-win64-shipping_eac_eos.exe",
                    L"fortniteclient-win64-shipping_be.exe"} : std::vector<W>{game.exe}))
                fail(L"Закройте " + game.title + L" перед изменением профиля.");
            if (undo) {
                restore(driverOnly ? nv : game.id, game.id == L"cs2" && !driverOnly ? config : fs::path{});
                result.status = driverOnly ? L"Восстановлены настройки NVIDIA." : L"Восстановлены настройки " + game.title + L".";
                return;
            }
            if (!driverOnly) {
                auto changes = gameChanges(game, config, selection.preset, renderer, selection.fpsLimit);
                applyChanges(game.id, changes, true);
                if (!matches(gameChanges(game, config, selection.preset, renderer, selection.fpsLimit)))
                    fail(L"Конфиг не совпадает с выбранным профилем после записи.");
                const bool quality = selection.preset == GamePreset::clarity;
                result.status = game.title + (quality ? L" · FPS + качество" : L" · Максимум FPS");
                if (game.id == L"fortnite")
                    result.status += renderer == FortniteRenderer::directX12 ? L" · DirectX 12" : L" · Performance";
                if (selection.fpsLimit) result.status += L" · лимит " + std::to_wstring(selection.fpsLimit) + L" FPS";
                result.status += L" — проверено по файлу.";
            }
            if (driverOnly || command == L"both") {
                if (!driverAllowed) { result.status += L" NVIDIA требует прав администратора."; return; }
                if (!nvidiaAvailable()) { result.status += L" Драйвер NVIDIA недоступен."; return; }
                const W text = nvidiaPlan(game, selection.nvidiaMaximum);
                result.status += (result.status.empty() ? W{} : L" ") + text;
            }
        } catch (const Error& e) {
            result.status += (result.status.empty() ? game.title + L" — " : L" ") + e.message;
            result.error = true;
        } catch (const std::exception& e) {
            result.status += (result.status.empty() ? game.title + L" — " : L" ") + errorText(e);
            result.error = true;
        }
    });
}

void positionSearch() {
    if (!app.search) return;
    const bool visible = (app.page == Page::tweaks || app.page == Page::tools) && !movingPage();
    RECT client{};
    GetClientRect(app.window, &client);
    const auto box = searchBox(contentWidth(logical(client.right)));
    MoveWindow(app.search, physical(box.left + 34), physical(box.top + 10 + captionHeight),
        physical(box.right - box.left - 45), physical(22), TRUE);
    ShowWindow(app.search, visible ? SW_SHOW : SW_HIDE);
}
void updateFrameTimer() {
    const bool visible = app.window && IsWindowVisible(app.window) && !IsIconic(app.window) && IsWindowEnabled(app.window);
    const auto rate = visible && app.animation.enabled && (app.animation.frameActive || app.busy)
        ? motion::framesPerSecond : 0u;
    const UINT fallback = app.animation.clock.arm(rate, motion::Clock::now()) ? 0u : 10u;
    if (fallback == app.animation.fallbackInterval) return;
    if (app.animation.fallbackInterval) KillTimer(app.window, motionTimer);
    app.animation.fallbackInterval = fallback && SetTimer(app.window, motionTimer, fallback, nullptr) ? fallback : 0;
}
void onAnimationTick() {
    app.animation.clock.consume();
    if (!app.window || !IsWindowVisible(app.window) || IsIconic(app.window)) { updateFrameTimer(); return; }
    auto& animation = app.animation;
    if (!animation.previous.dc && !IsRectEmpty(&animation.damage)) {
        InvalidateRect(app.window, &animation.damage, FALSE);
    } else redraw();
    UpdateWindow(app.window);
}
bool waitForInput(DWORD timeout = INFINITE) {
    const HANDLE timer = app.animation.clock.waitHandle();
    const DWORD count = timer ? 1 : 0;
    const auto wake = MsgWaitForMultipleObjectsEx(count, timer ? &timer : nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (timer && wake == WAIT_OBJECT_0) onAnimationTick();
    return wake != WAIT_FAILED;
}
void setLogicalMapping(HDC dc) {
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, 96, 96, nullptr);
    SetViewportExtEx(dc, app.dpi, app.dpi, nullptr);
}
bool copyBackdrop(HDC device, HDC target, int width, int height, const RECT* update = nullptr) {
    auto& backdropFrame = app.animation.background;
    const bool same = backdropFrame.dc && backdropFrame.width == width && backdropFrame.height == height &&
        app.animation.backgroundDpi == app.dpi;
    if (!backdropFrame.ensure(device, width, height)) return false;
    if (!same) {
        const int saved = SaveDC(backdropFrame.dc);
        if (!saved) return false;
        setLogicalMapping(backdropFrame.dc);
        OffsetViewportOrgEx(backdropFrame.dc, 0, physical(captionHeight), nullptr);
        {
            Painter painter(backdropFrame.dc);
            backdrop(painter, logical(width), logical(height) - captionHeight);
        }
        RestoreDC(backdropFrame.dc, saved);
        app.animation.backgroundDpi = app.dpi;
    }
    const int bar = physical(captionHeight);
    const RECT full{0, bar, width, height};
    RECT rect = full;
    if (update && !IntersectRect(&rect, &full, update)) return true;
    return height > bar && BitBlt(target, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        backdropFrame.dc, rect.left, rect.top, SRCCOPY);
}
bool drawFrame(HDC device, HDC target, int width, int height, bool maximized, bool cache, const RECT* update = nullptr) {
    if (width <= 0 || height <= 0) return false;
    const int saved = SaveDC(target);
    if (!saved) return false;
    const bool cachedBackground = cache && copyBackdrop(device, target, width, height, update);
    if (update) IntersectClipRect(target, update->left, update->top, update->right, update->bottom);
    setLogicalMapping(target);
    renderWindow(target, logical(width), logical(height), maximized, cachedBackground);
    RestoreDC(target, saved);
    return true;
}
bool composeTransition(HDC device, HDC target, int width, int height, bool maximized) {
    auto& animation = app.animation;
    const auto& previous = animation.previous;
    auto& destination = animation.destination;
    if (!animation.page.running(animation.now) || !previous.dc || previous.width != width ||
            previous.height != height || !destination.ensure(device, width, height)) return false;
    const bool first = !animation.destinationReady;
    if (first) {
        if (!drawFrame(device, destination.dc, width, height, maximized, true)) return false;
        animation.destinationReady = true;
        animation.now = animation.page.start = motion::Clock::now();
    }
    GdiFlush();
    auto& frame = animation.frame;
    if (first) std::memcpy(frame.pixels, destination.pixels, static_cast<size_t>(width) * height * sizeof *frame.pixels);
    const auto layout = contentWidth(logical(width));
    const int x = std::max(0, physical(layout.x - 12)), y = physical(captionHeight + headerHeight + 1);
    const int bodyHeight = height - physical(statusHeight + 1) - y, bodyWidth = std::min(width, physical(layout.end + 12)) - x;
    const double progress = animation.page.value(animation.now);
    if (bodyWidth > 0 && bodyHeight > 0) {
        const int rise = std::min(bodyHeight, physical(static_cast<int>(std::lround(11 * (1 - progress)))));
        const auto opacity = static_cast<unsigned>(250 * (1 - progress));
        for (int offset = 0; offset < bodyHeight; ++offset) {
            const auto next = offset < rise && animation.background.pixels ?
                animation.background.row(y + offset) : destination.row(y + std::max(0, offset - rise));
            motion::blendRow(frame.row(y + offset) + x, previous.row(y + offset) + x, next + x, bodyWidth, opacity);
        }
    }
    const int bar = physical(captionHeight);
    if (animation.background.dc) BitBlt(target, 0, bar, physical(railWidth), height - bar, animation.background.dc, 0, bar, SRCCOPY);
    const auto originalHits = app.hits.size();
    const int saved = SaveDC(target);
    if (saved) {
        setLogicalMapping(target);
        OffsetViewportOrgEx(target, 0, bar, nullptr);
        { Painter painter(target); navigation(painter, logical(height) - captionHeight); }
        RestoreDC(target, saved);
    }
    app.hits.resize(originalHits);
    animation.frameActive = true;
    return true;
}
void stopTransition() {
    app.animation.page.snap(1);
    app.animation.previous.clear();
    app.animation.destination.clear();
    app.animation.destinationReady = false;
}
void readMotionPreference() {
    BOOL enabled = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) enabled = FALSE;
    if (app.animation.enabled == (enabled != FALSE)) return;
    app.animation.enabled = enabled != FALSE;
    app.animation.controls.clear();
    app.animation.rail.snap(static_cast<int>(app.page));
    if (!app.animation.enabled) {
        stopTransition();
        app.animation.frameActive = false;
        updateFrameTimer();
    }
}
void navigate(Page page) {
    if (app.page == page) return;
    if (app.animation.enabled && app.animation.ready &&
        app.animation.previous.ensure(app.animation.frame.dc, app.animation.frame.width, app.animation.frame.height)) {
        auto& previous = app.animation.previous;
        BitBlt(previous.dc, 0, 0, previous.width, previous.height, app.animation.frame.dc, 0, 0, SRCCOPY);
        app.animation.destinationReady = false;
        app.animation.page.snap(0);
        app.animation.page.set(1, motion::Clock::now(), 225);
    } else stopTransition();
    app.page = page;
    app.scroll = 0;
    app.focus = -1;
    app.query.clear();
    app.category.clear();
    app.expandedItem.clear();
    app.activeOnly = false;
    SetWindowTextW(app.search, L"");
    positionSearch();
    redraw();
}
void dispatch(const W& id) {
    if (id == L"theme") {
        lightTheme = !lightTheme;
        stopTransition();
        app.animation.backgroundDpi = 0;
        if (app.editBrush) DeleteObject(app.editBrush);
        app.editBrush = CreateSolidBrush(surfaceTone(fieldColor));
        if (app.search) InvalidateRect(app.search, nullptr, TRUE);
        try { write({Kind::user, appearanceKey, L"Light", {}, {}}, dword(lightTheme)); }
        catch (const Error& e) { putStatus(e.message, true); }
        const BOOL dark = !lightTheme;
        DwmSetWindowAttribute(app.window, 20, &dark, sizeof dark);
        redraw();
        return;
    }
    if (id == L"window-min") { SendMessageW(app.window, WM_SYSCOMMAND, SC_MINIMIZE, 0); return; }
    if (id == L"window-max") {
        SendMessageW(app.window, WM_SYSCOMMAND, IsZoomed(app.window) ? SC_RESTORE : SC_MAXIMIZE, 0);
        return;
    }
    if (id == L"window-close") { SendMessageW(app.window, WM_CLOSE, 0, 0); return; }
    if (id.starts_with(L"category:")) {
        app.category = id.substr(9);
        if (app.category.empty()) app.activeOnly = false;
        app.expandedItem.clear();
        app.scroll = 0;
        app.focus = -1;
        redraw();
        return;
    }
    if (id.starts_with(L"detail:")) {
        const W target = id.substr(7);
        app.expandedItem = app.expandedItem == target ? W{} : target;
        redraw();
        return;
    }
    if (id == L"active-filter" || id == L"reset-filter") {
        if (id == L"active-filter") app.activeOnly = !app.activeOnly;
        else {
            app.category.clear();
            app.activeOnly = false;
            SetWindowTextW(app.search, L"");
        }
        app.expandedItem.clear();
        app.scroll = 0;
        app.focus = -1;
        redraw();
        return;
    }
    if (id == L"fort-performance" || id == L"fort-dx12") {
        app.rendererChosen = true;
        app.fortRenderer = id == L"fort-dx12" ? FortniteRenderer::directX12 : FortniteRenderer::performance;
        redraw();
        return;
    }
    if (id == L"fort-launch") {
        const auto flags = fortniteFlags(app.fortRenderer);
        if (copyText(app.window, flags))
            putStatus(L"Скопировано: " + flags + L". Вставьте в параметры запуска Fortnite в Epic Games Launcher.");
        else putStatus(L"Не удалось скопировать параметры запуска.", true);
        return;
    }
    if (id == L"nav-home") navigate(Page::dashboard);
    else if (id == L"nav-tweaks") navigate(Page::tweaks);
    else if (id == L"nav-games") navigate(Page::games);
    else if (id == L"nav-tools") navigate(Page::tools);
    else if (id == L"nav-recovery") navigate(Page::recovery);
    else if (!app.busy) {
        if (id == L"elevate") elevate();
        else if (id == L"apply-selected") applySelected();
        else if (id == L"discard-selected") {
            app.pending.clear();
            putStatus(L"Выбор твиков сброшен.");
        }
        else if (id == L"refresh") work([](Result& result) { result.status = L"Состояние настроек обновлено."; });
        else if (id == L"recommended" || id == L"all") bulk(id == L"recommended");
        else if (id == L"restore") allRestore();
        else {
            const auto separator = id.find(L':');
            if (separator == W::npos) return;
            const auto type = id.substr(0, separator), target = id.substr(separator + 1);
            if (type == L"item") one(target);
            else if (type == L"snapshot") restoreOne(target);
            else if (type == L"preset-max" || type == L"preset-quality") {
                auto& choice = app.profileChoices.at(target);
                choice.nvidiaMaximum = type == L"preset-max";
                choice.preset = choice.nvidiaMaximum ? GamePreset::maximumFps : GamePreset::clarity;
                redraw();
            } else if (type == L"driver-min" || type == L"driver-max") {
                auto& choice = app.profileChoices.at(target);
                choice.nvidiaMaximum = type == L"driver-max";
                if (choice.nvidiaMaximum) choice.preset = GamePreset::maximumFps;
                redraw();
            } else if (type == L"fps-next") {
                constexpr std::array<unsigned, 6> limits{0, 60, 120, 144, 165, 240};
                auto& limit = app.profileChoices.at(target).fpsLimit;
                const auto current = std::find(limits.begin(), limits.end(), limit);
                limit = current == limits.end() || current + 1 == limits.end() ? limits.front() : *(current + 1);
                redraw();
            }
            else profile(type, target);
        }
    }
}

void initMonitor() {
    if (PdhOpenQueryW(nullptr, 0, &app.gpuQuery) == ERROR_SUCCESS)
        PdhAddEnglishCounterW(app.gpuQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &app.gpuCounter);
    metrics();
}
void searchFont() {
    if (app.editFont) DeleteObject(app.editFont);
    app.editFont = CreateFontW(-physical(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(app.search, WM_SETFONT, reinterpret_cast<WPARAM>(app.editFont), TRUE);
}
void dragList(int y) {
    const auto travel = app.scrollTrack.bottom - app.scrollTrack.top - (app.scrollThumb.bottom - app.scrollThumb.top);
    if (travel <= 0) return;
    app.scroll = MulDiv(std::clamp(y - app.scrollTrack.top - app.scrollDrag, 0L, travel), app.scrollLimit, travel);
    redraw();
}
POINT logicalPointer(POINT pt) { return {logical(pt.x), logical(pt.y) - captionHeight}; }
POINT screenPointer(HWND window, LPARAM coordinates) {
    POINT pt{GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates)};
    ScreenToClient(window, &pt);
    return pt;
}
int itemAt(POINT pt) {
    if (pt.x >= railWidth && pt.y > headerHeight && movingPage()) return -1;
    for (int i = static_cast<int>(app.hits.size()) - 1; i >= 0; --i)
        if (PtInRect(&app.hits[i].box, pt)) return i;
    return -1;
}
void pointerMoved(HWND window, POINT pt, bool nonClient) {
    const POINT next = logicalPointer(pt);
    if (app.scrollDrag >= 0) { dragList(next.y); return; }
    const bool changed = next.x != app.pointer.x || next.y != app.pointer.y;
    app.pointer = next;
    if (changed) redraw();
    TRACKMOUSEEVENT track{sizeof track, TME_LEAVE | (nonClient ? TME_NONCLIENT : 0u), window, 0};
    TrackMouseEvent(&track);
    if (!nonClient && app.pointer.y >= -captionHeight)
        SetCursor(LoadCursorW(nullptr, itemAt(next) >= 0 ? IDC_HAND : IDC_ARROW));
}
void buttonDown(HWND window, POINT pt) {
    app.pointer = pt;
    const int selected = itemAt(pt);
    if (selected < 0) return;
    app.animation.pressed = app.hits[selected].action;
    SetCapture(window);
    SetFocus(window);
    redraw();
}
void buttonUp(HWND window, POINT pt) {
    const W pressed = std::move(app.animation.pressed);
    app.animation.pressed.clear();
    app.pointer = pt;
    if (GetCapture() == window) ReleaseCapture();
    const int selected = itemAt(pt);
    if (selected >= 0 && !pressed.empty() && (pressed == app.hits[selected].action)) {
        app.focus = selected;
        dispatch(pressed);
    }
    redraw();
}
LRESULT frameHit(HWND window, LPARAM coordinates) {
    const POINT pt = screenPointer(window, coordinates);
    RECT client{};
    GetClientRect(window, &client);
    if (!IsZoomed(window)) {
        const UINT dpi = static_cast<UINT>(app.dpi);
        const int horizontal = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        const int vertical = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        const bool left = pt.x < horizontal, right = pt.x >= client.right - horizontal;
        const bool top = pt.y < vertical, bottom = pt.y >= client.bottom - vertical;
        if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
    }
    if (pt.y >= physical(captionHeight)) return HTCLIENT;
    const POINT position{logical(pt.x), logical(pt.y)};
    if (position.x >= logical(client.right) - 248 && position.x < logical(client.right) - 144 &&
        position.y >= 6 && position.y < captionHeight - 3) return HTCLIENT;
    for (int i = 0; i < 3; ++i) {
        auto box = captionButton(logical(client.right), i);
        if (PtInRect(&box, position)) return i == 1 ? HTMAXBUTTON : HTCLIENT;
    }
    return HTCAPTION;
}
LRESULT CALLBACK searchProc(HWND window, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (wp == VK_ESCAPE || wp == VK_TAB || wp == VK_RETURN)) {
        SetFocus(app.window);
        return 0;
    }
    return DefSubclassProc(window, msg, wp, lp);
}
LRESULT CALLBACK windowProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE: {
        auto& rect = wp ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] : *reinterpret_cast<RECT*>(lp);
        if (IsZoomed(window)) {
            MONITORINFO monitor{sizeof monitor};
            const auto screen = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
            RECT work{};
            if (GetMonitorInfoW(screen, &monitor) && IntersectRect(&work, &rect, &monitor.rcWork))
                rect = work;
        }
        return 0;
    }
    case WM_NCPAINT: return 0;
    case WM_NCHITTEST: return frameHit(window, lp);
    case WM_NCACTIVATE: return DefWindowProcW(window, msg, wp, -1);
    case WM_NCMOUSEMOVE:
        pointerMoved(window, screenPointer(window, lp), true);
        break;
    case WM_NCMOUSELEAVE:
        app.pointer = {-100, -100};
        redraw();
        break;
    case WM_NCLBUTTONDOWN:
        if (wp == HTMAXBUTTON) { buttonDown(window, logicalPointer(screenPointer(window, lp))); return 0; }
        break;
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { dispatch(L"window-max"); return 0; }
        break;
    case WM_NCLBUTTONUP:
        if (wp == HTMAXBUTTON && !app.animation.pressed.empty()) {
            buttonUp(window, logicalPointer(screenPointer(window, lp)));
            return 0;
        }
        break;
    case WM_CREATE: {
        app.window = window;
        app.dpi = static_cast<int>(GetDpiForWindow(window));
        const BOOL dark = !lightTheme;
        DwmSetWindowAttribute(window, 20, &dark, sizeof dark);
        const DWORD corners = 2;
        DwmSetWindowAttribute(window, 33, &corners, sizeof corners);
        readMotionPreference();
        app.editBrush = CreateSolidBrush(surfaceTone(fieldColor));
        app.search = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 0, 0, window, reinterpret_cast<HMENU>(101),
            GetModuleHandleW(nullptr), nullptr);
        SetWindowSubclass(app.search, searchProc, 1, 0);
        SendMessageW(app.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Поиск по названию"));
        SendMessageW(app.search, EM_SETLIMITTEXT, 128, 0);
        searchFont();
        positionSearch();
        initMonitor();
        SetTimer(window, metricsTimer, 1000, nullptr);
        work([](Result&) {});
        return 0;
    }
    case WM_SETTINGCHANGE: readMotionPreference(); positionSearch(); redraw(); break;
    case WM_ENABLE: updateFrameTimer(); redraw(); break;
    case WM_SIZE:
        stopTransition();
        app.animation.ready = false;
        updateFrameTimer();
        positionSearch();
        redraw();
        return 0;
    case WM_DPICHANGED: {
        app.dpi = HIWORD(wp);
        const auto r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        searchFont();
        positionSearch();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {physical(890), physical(674)};
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wp), foregroundTone(ink));
        SetBkColor(reinterpret_cast<HDC>(wp), surfaceTone(fieldColor));
        return reinterpret_cast<LRESULT>(app.editBrush);
    case WM_COMMAND:
        if (LOWORD(wp) == 101 && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) redraw();
        if (LOWORD(wp) == 101 && HIWORD(wp) == EN_CHANGE) {
            wchar_t text[129]{};
            GetWindowTextW(app.search, text, 129);
            app.query = text;
            app.scroll = 0;
            redraw();
        }
        return 0;
    case WM_MOUSEMOVE: {
        pointerMoved(window, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, false);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const POINT point = logicalPointer({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (PtInRect(&app.scrollTrack, point)) {
            app.scrollDrag = PtInRect(&app.scrollThumb, point) ? point.y - app.scrollThumb.top :
                (app.scrollThumb.bottom - app.scrollThumb.top) / 2;
            app.focus = -1;
            SetCapture(window);
            dragList(point.y);
        } else buttonDown(window, point);
        return 0;
    }
    case WM_CAPTURECHANGED: app.scrollDrag = -1; app.animation.pressed.clear(); redraw(); return 0;
    case WM_MOUSELEAVE: app.pointer = {-100, -100}; redraw(); return 0;
    case WM_MOUSEWHEEL:
        if (isScrollable(app.page) || app.page == Page::games) {
            app.scroll = std::clamp(app.scroll - GET_WHEEL_DELTA_WPARAM(wp) * rowHeight / WHEEL_DELTA, 0, app.scrollLimit);
            app.focus = -1;
            redraw();
        }
        return 0;
    case WM_LBUTTONUP: {
        if (app.scrollDrag >= 0) { ReleaseCapture(); app.scrollDrag = -1; return 0; }
        buttonUp(window, logicalPointer({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && !app.expandedItem.empty()) {
            app.expandedItem.clear();
            app.focus = -1;
            redraw();
        } else if (wp == VK_TAB && !app.hits.empty()) {
            const auto n = static_cast<int>(app.hits.size());
            const bool backwards = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const int step = backwards ? -1 : 1;
            if (app.focus < 0) app.focus = backwards ? 0 : n - 1;
            app.focus = (app.focus + step + n) % n;
            redraw();
        } else if ((wp == VK_RETURN || wp == VK_SPACE) && app.focus >= 0 && app.focus < static_cast<int>(app.hits.size())) {
            const W action = app.hits[app.focus].action;
            dispatch(action);
        } else if ((wp == VK_F3 || (wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000))) && IsWindowVisible(app.search)) {
            SetFocus(app.search);
            redraw();
        }
        else if ((wp == VK_NEXT || wp == VK_PRIOR || wp == VK_UP || wp == VK_DOWN) &&
            (isScrollable(app.page) || app.page == Page::games)) {
            const int step = wp == VK_NEXT || wp == VK_PRIOR ? app.height - listTop - statusHeight : rowHeight;
            app.scroll = std::clamp(app.scroll + ((wp == VK_NEXT || wp == VK_DOWN) ? step : -step), 0, app.scrollLimit);
            app.focus = -1;
            redraw();
        }
        return 0;
    case WM_TIMER:
        if (wp == metricsTimer) { metrics(); tickPriority(); redraw(); }
        else if (wp == motionTimer) onAnimationTick();
        return 0;
    case resultMessage: {
        std::unique_ptr<Result> result(reinterpret_cast<Result*>(lp));
        app.busy = false;
        app.states = std::move(result->states);
        app.games = std::move(result->games);
        const auto fort = app.games.find(L"fortnite");
        if (!app.rendererChosen && fort != app.games.end() && !fort->second.renderer.empty())
            app.fortRenderer = fort->second.renderer == L"DirectX 12" ? FortniteRenderer::directX12 : FortniteRenderer::performance;
        app.snapshots = std::move(result->snapshots);
        app.nvidia = result->nvidia;
        for (const auto& id : result->applied) app.pending.erase(id);
        if (!result->error) {
            std::erase_if(app.pending, [](const auto& choice) {
                const int current = state(choice.first);
                return choice.second ? current == 1 || current == 3 : current == 0;
            });
        }
        putStatus(result->status.empty() ? L"Готово" : result->status, result->error);
        if (!result->report.empty()) report(result->report, result->error);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(window, &ps);
        RECT client{};
        GetClientRect(window, &client);
        auto& animation = app.animation;
        animation.now = motion::Clock::now();
        const bool retained = animation.ready && animation.frame.width == client.right && animation.frame.height == client.bottom;
        const bool buffered = animation.frame.ensure(dc, client.right, client.bottom);
        const HDC target = buffered ? animation.frame.dc : dc;
        const bool maximized = IsZoomed(window) != FALSE;
        const bool composed = buffered && composeTransition(dc, target, client.right, client.bottom, maximized);
        if (composed || drawFrame(dc, target, client.right, client.bottom, maximized, buffered,
                buffered && retained ? &ps.rcPaint : nullptr)) {
            if (buffered) {
                const auto& rect = ps.rcPaint;
                BitBlt(dc, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                    target, rect.left, rect.top, SRCCOPY);
            }
            animation.ready = buffered;
        }
        EndPaint(window, &ps);
        if (animation.previous.dc && !animation.page.running(animation.now)) {
            stopTransition();
            positionSearch();
        }
        updateFrameTimer();
        return 0;
    }
    case WM_CLOSE:
        if (app.busy) { putStatus(L"Дождитесь завершения текущей операции."); return 0; }
        if (!app.pending.empty() && !yes(L"Закрыть Light Tweeker? Выбранные переключатели ещё не применены.")) return 0;
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, motionTimer);
        app.animation.clock.close();
        app.animation.frame.clear();
        app.animation.previous.clear();
        app.animation.destination.clear();
        app.animation.background.clear();
        runtimeOff();
        if (app.gpuQuery) PdhCloseQuery(app.gpuQuery);
        if (app.editBrush) DeleteObject(app.editBrush);
        if (app.editFont) DeleteObject(app.editFont);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

void preview(const fs::path& path, Page page, int width = 1120, int height = 700, int dpi = 96, bool expanded = false) {
    app.dpi = dpi;
    const int w = physical(width), h = physical(height + captionHeight);
    app.page = page;
    Result result;
    refresh(result);
    app.games = std::move(result.games);
    app.states = std::move(result.states);
    app.snapshots = std::move(result.snapshots);
    app.nvidia = result.nvidia;
    if (expanded) {
        dispatch(L"category:Ввод");
        dispatch(L"detail:menu-delay");
        one(L"menu-delay");
    }
    initMonitor();
    for (int i = 0; i < (page == Page::dashboard ? 3 : 1); ++i) { Sleep(1000); metrics(); }
    if (app.gpuQuery) PdhCloseQuery(app.gpuQuery);
    const HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, static_cast<DWORD>(w * h * 4)};
    void* bits = nullptr;
    const auto bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) fail(L"Не удалось создать изображение.");
    const auto previous = SelectObject(dc, bmp);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, 96, 96, nullptr);
    SetViewportExtEx(dc, dpi, dpi, nullptr);
    app.animation.now = motion::Clock::now();
    renderWindow(dc, width, height + captionHeight, false);
    GdiFlush();
    BITMAPFILEHEADER file{0x4d42, static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + w * h * 4),
        0, 0, static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER))};
    Bytes bytes;
    auto append = [&](const void* data, size_t size) {
        const auto begin = static_cast<const unsigned char*>(data);
        bytes.insert(bytes.end(), begin, begin + size);
    };
    append(&file, sizeof file);
    append(&info.bmiHeader, sizeof(BITMAPINFOHEADER));
    append(bits, w * h * 4);
    SelectObject(dc, previous);
    DeleteObject(bmp);
    DeleteDC(dc);
    atomicFile(path, bytes);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    using namespace fp;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR gdiplus = 0;
    if (Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr) != Gdiplus::Ok) return 1;
    struct GraphicsRuntime { ULONG_PTR token; ~GraphicsRuntime() { Gdiplus::GdiplusShutdown(token); } } graphics{gdiplus};
    int argc = 0;
    const auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    const W option = argc >= 2 ? args[1] : L"";
    try {
        const auto appearance = read(Kind::user, appearanceKey, L"Light");
        lightTheme = appearance.type == REG_DWORD + 1 && number(appearance) != 0;
    } catch (const Error&) {}
    if ((argc == 3 || (argc == 4 && (W(args[3]) == L"light" || W(args[3]) == L"dark"))) &&
        (option == L"--self-test" || option == L"--preview" || option == L"--preview-games" ||
            option == L"--preview-tweaks" || option == L"--preview-tools" || option == L"--preview-small" ||
            option == L"--preview-recovery")) {
        int status = 0;
        try {
            const auto path = fs::absolute(args[2]);
            if (argc == 4) lightTheme = W(args[3]) == L"light";
            if (option == L"--self-test") selfTest(path);
            else if (option == L"--preview-small") preview(path, Page::tweaks, 874, 635, 144);
            else preview(path, option == L"--preview-games" ? Page::games : option == L"--preview-tweaks" ? Page::tweaks :
                option == L"--preview-tools" ? Page::tools : option == L"--preview-recovery" ? Page::recovery : Page::dashboard,
                1120, 700, 96, option == L"--preview-tweaks");
        } catch (const Error& error) {
            OutputDebugStringW(error.message.c_str());
            status = 1;
        } catch (...) { status = 1; }
        LocalFree(args);
        return status;
    }
    if ((argc == 3 || argc == 5) && option == L"--page" && args[2][0] >= L'0' && args[2][0] <= L'4' && args[2][1] == L'\0')
        app.page = static_cast<Page>(args[2][0] - L'0');
    if (argc == 5 && option == L"--page" && W(args[3]) == L"--pending") {
        const W entries = args[4];
        if (entries.size() < 4096) for (size_t begin = 0; begin < entries.size();) {
            const auto end = entries.find(L',', begin);
            if (end == W::npos) break;
            const auto eq = entries.find(L'=', begin);
            if (eq != W::npos && eq + 2 == end) {
                const W id = entries.substr(begin, eq - begin);
                const auto item = findItem(id);
                const auto value = entries[eq + 1];
                if (item && !item->action && (value == L'0' || value == L'1')) app.pending[id] = value == L'1';
            }
            begin = end + 1;
        }
    }
    LocalFree(args);
    app.elevated = admin();
    app.mutex = CreateMutexW(nullptr, FALSE, app.elevated ? L"Local\\FramePilotAdmin" : L"Local\\FramePilot");
    if (!app.mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (app.mutex) CloseHandle(app.mutex);
        MessageBoxW(nullptr, L"Light Tweeker уже открыт.", appName, MB_OK);
        return 0;
    }
    INITCOMMONCONTROLSEX common{sizeof common, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    WNDCLASSW cls{};
    cls.style = CS_DBLCLKS;
    cls.hInstance = instance;
    cls.lpfnWndProc = windowProc;
    cls.lpszClassName = L"FramePilot";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassW(&cls);
    cls.lpfnWndProc = reportProc;
    cls.lpszClassName = L"FramePilotReport";
    cls.hbrBackground = nullptr;
    RegisterClassW(&cls);
    const int dpi = GetDpiForSystem();
    const auto window = CreateWindowExW(mainWindowExStyle, L"FramePilot", appName, mainWindowStyle,
        CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1150, dpi, 96), MulDiv(735, dpi, 96), nullptr, nullptr, instance, nullptr);
    if (!window) return 1;
    applyCustomFrame(window);
    ShowWindow(window, show);
    UpdateWindow(window);
    MSG msg{};
    while (waitForInput()) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CloseHandle(app.mutex);
    return static_cast<int>(msg.wParam);
}
