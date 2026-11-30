#include "engine.hpp"
#include <winternl.h>
#include <audioclient.h>
#include <d3dkmthk.h>
#include <dxgi.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace fp {
namespace {
const W explorer = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
const W xbox = L"Software\\Microsoft\\GameBar";
const W dvr = L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR";
const W graphics = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
const W mmcss = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Multimedia\\SystemProfile";

Change user(const W& key, const W& name, DWORD value) { return change(Kind::user, key, name, dword(value)); }
Change machine(const W& key, const W& name, DWORD value) { return change(Kind::machine, key, name, dword(value)); }
Change spi(UINT setting, DWORD value) { return change(Kind::spi, {}, std::to_wstring(setting), dword(value)); }
std::function<W()> settings(const W& uri) {
    return [uri] { launch(uri); return L"Открыто окно Windows."; };
}
std::function<W()> command(const W& exe, const W& args, DWORD timeout = 30000) {
    return [=] { return checked(run(systemExe(exe), args, timeout)); };
}
std::function<W()> script(const W& text) {
    return [text] { return checked(powershell(text)); };
}

std::vector<Change> power() {
    const W ultimate = L"{e9a42b02-d5df-448d-aa00-03f14749eb61}";
    W target = ultimate;
    std::vector<Change> edits;
    if (!read(Kind::powerScheme, ultimate).type) {
        GUID value{};
        wchar_t out[40]{};
        if (FAILED(CoCreateGuid(&value))) fail(L"Не удалось создать идентификатор плана.");
        StringFromGUID2(value, out, 40);
        target = lower(out);
        edits.push_back(change(Kind::powerScheme, target, ultimate, dword(1)));
    }
    edits.push_back(change(Kind::activePower, {}, {}, string(target)));
    return edits;
}

std::vector<Change> mouse() {
    auto current = read(Kind::spi, {}, std::to_wstring(SPI_GETMOUSE));
    auto desired = current;
    if (desired.bytes.size() != sizeof(int) * 3) fail(L"Не удалось прочитать параметры мыши.");
    std::fill(desired.bytes.begin() + 2 * sizeof(int), desired.bytes.end(), static_cast<unsigned char>(0));
    return {{Kind::spi, {}, std::to_wstring(SPI_GETMOUSE), std::move(current), std::move(desired)}};
}

bool supportsHags() {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    bool supported = false;
    for (UINT i = 0; !supported; ++i) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        const HRESULT result = adapter->GetDesc1(&desc);
        adapter->Release();
        if (FAILED(result) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        D3DKMT_OPENADAPTERFROMLUID open{desc.AdapterLuid, 0};
        if (D3DKMTOpenAdapterFromLuid(&open) < 0) continue;
        D3DKMT_WDDM_2_7_CAPS caps{};
        D3DKMT_QUERYADAPTERINFO info{open.hAdapter, KMTQAITYPE_WDDM_2_7_CAPS, &caps, sizeof caps};
        supported = D3DKMTQueryAdapterInfo(&info) >= 0 && caps.HwSchSupported;
        D3DKMT_CLOSEADAPTER close{open.hAdapter};
        D3DKMTCloseAdapter(&close);
    }
    factory->Release();
    return supported;
}

std::vector<Change> windowed() {
    if (windowsBuild() < 22621) fail(L"Требуется Windows 11 22H2 или новее.");
    auto before = read(Kind::user, graphics, L"DirectXUserGlobalSettings");
    const auto text = str(before);
    W value;
    for (size_t start = 0; start < text.size();) {
        const auto end = text.find(L';', start);
        const auto field = text.substr(start, end == W::npos ? end : end - start);
        if (!field.empty() && !lower(field).starts_with(L"swapeffectupgradeenable=")) value += field + L";";
        if (end == W::npos) break;
        start = end + 1;
    }
    value += L"SwapEffectUpgradeEnable=1;";
    return {{Kind::user, graphics, L"DirectXUserGlobalSettings", std::move(before), string(value)}};
}

std::vector<Change> disableAdapterFeatures(const W& keywords) {
    const auto adapters = checked(powershell(
        L"$keywords=@(" + keywords + L"); Get-NetAdapter -Physical | ForEach-Object { "
        L"$a=$_; foreach ($k in $keywords) { "
        L"$p=$a | Get-NetAdapterAdvancedProperty -RegistryKeyword $k -ErrorAction SilentlyContinue; "
        L"if ($p -and $p.ValidRegistryValues -contains '0') { "
        L"$path=(Get-PnpDeviceProperty -InstanceId $a.PnPDeviceID -KeyName DEVPKEY_Device_Driver).Data; "
        L"Write-Output ($path + '|' + $k) } } }"));
    const W networkClass = L"{4d36e972-e325-11ce-bfc1-08002be10318}\\";
    std::wistringstream paths(adapters);
    std::vector<Change> edits;
    for (W row; std::getline(paths, row);) {
        const auto split = row.find(L'|');
        if (split == W::npos) fail(L"Получен неизвестный формат данных сетевого адаптера.");
        const auto path = lower(trim(row.substr(0, split)));
        const auto name = trim(row.substr(split + 1));
        if (!path.starts_with(networkClass) || path.size() != networkClass.size() + 4 ||
            path.find_first_not_of(L"0123456789", networkClass.size()) != W::npos ||
            keywords.find(L"'" + name + L"'") == W::npos)
            fail(L"Не удалось определить раздел драйвера сетевого адаптера.");
        const W key = L"SYSTEM\\CurrentControlSet\\Control\\Class\\" + path;
        auto existing = read(Kind::machine, key, name);
        if (existing.type && existing.type != REG_SZ + 1 && existing.type != REG_DWORD + 1)
            fail(L"Неизвестный тип параметра драйвера: " + name);
        const auto desired = existing.type == REG_DWORD + 1 ? dword(0) : string(L"0");
        edits.push_back({Kind::machine, key, name, std::move(existing), desired});
    }
    if (edits.empty()) fail(L"Ни один физический адаптер не сообщил о поддержке настройки.");
    return edits;
}

W timerReport() {
    using Query = LONG(NTAPI*)(ULONG*, ULONG*, ULONG*);
    const auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution"));
    TIMECAPS caps{};
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::wostringstream out;
    out << L"QueryPerformanceCounter: " << frequency.QuadPart << L" Гц\r\n";
    if (timeGetDevCaps(&caps, sizeof caps) == TIMERR_NOERROR)
        out << L"timeBeginPeriod: " << caps.wPeriodMin << L"–" << caps.wPeriodMax << L" мс\r\n";
    ULONG coarse = 0, fine = 0, current = 0;
    if (query && query(&coarse, &fine, &current) >= 0) {
        out << std::fixed << std::setprecision(3)
            << L"Системный таймер: " << current / 10000.0 << L" мс\r\n"
            << L"Диапазон: " << fine / 10000.0 << L"–" << coarse / 10000.0 << L" мс\r\n";
    }
    out << L"Системный период и период, запрошенный отдельным процессом, могут отличаться.";
    return out.str();
}

W displayReport() {
    std::wostringstream report;
    unsigned count = 0;
    for (DWORD i = 0;; ++i) {
        DISPLAY_DEVICEW device{sizeof device};
        if (!EnumDisplayDevicesW(nullptr, i, &device, 0)) break;
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || (device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)) continue;
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        if (!EnumDisplaySettingsW(device.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) continue;
        report << L"Экран " << ++count << L" · " << mode.dmPelsWidth << L" × " << mode.dmPelsHeight << L" · ";
        if (mode.dmDisplayFrequency > 1) report << mode.dmDisplayFrequency << L" Гц";
        else report << L"частота управляется драйвером";
        report << L"\r\n";
        DWORD highest = mode.dmDisplayFrequency;
        for (DWORD index = 0;; ++index) {
            DEVMODEW available{};
            available.dmSize = sizeof available;
            if (!EnumDisplaySettingsW(device.DeviceName, index, &available)) break;
            if (available.dmPelsWidth == mode.dmPelsWidth && available.dmPelsHeight == mode.dmPelsHeight &&
                available.dmBitsPerPel == mode.dmBitsPerPel && !(available.dmDisplayFlags & DM_INTERLACED))
                highest = std::max(highest, available.dmDisplayFrequency);
        }
        if (highest > 1) report << L"Максимум при этом разрешении · " << highest << L" Гц\r\n\r\n";
    }
    if (!count) fail(L"Windows не сообщила видеорежимы активных экранов.");
    return report.str();
}

W audioReport() {
    const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Com { HRESULT hr; ~Com() { if (SUCCEEDED(hr)) CoUninitialize(); } } com{init};
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) fail(message(static_cast<DWORD>(init)));
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* endpoint = nullptr;
    IAudioClient* audio = nullptr;
    struct Release {
        IMMDeviceEnumerator*& e; IMMDevice*& d; IAudioClient*& a;
        ~Release() { if (a) a->Release(); if (d) d->Release(); if (e) e->Release(); }
    } release{enumerator, endpoint, audio};
    const auto test = [](HRESULT hr) { if (FAILED(hr)) fail(message(static_cast<DWORD>(hr))); };
    test(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)));
    test(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint));
    test(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audio)));
    REFERENCE_TIME period = 0, minimum = 0;
    test(audio->GetDevicePeriod(&period, &minimum));
    WAVEFORMATEX* mix = nullptr;
    test(audio->GetMixFormat(&mix));
    std::wostringstream result;
    result << std::fixed << std::setprecision(2) << L"Период аудиодвижка: " << period / 10000.0 << L" мс\r\n"
        << L"Минимальный период устройства: " << minimum / 10000.0 << L" мс\r\n"
        << L"Формат микшера: " << mix->nSamplesPerSec << L" Гц, " << mix->nChannels << L" канал(а)\r\n";
    CoTaskMemFree(mix);
    result << L"\r\n" << checked(powershell(L"Get-CimInstance Win32_SoundDevice | Select-Object Name,Status | Format-Table -AutoSize | Out-String"));
    return result.str();
}

std::vector<Change> bcdDefaults() {
    if (managed(L"platform-clock")) fail(L"Сначала выключите твик BCD Platform Clock.");
    std::vector<Change> result;
    for (const auto name : {L"useplatformclock", L"useplatformtick", L"disabledynamictick"})
        result.push_back(change(Kind::bcd, {}, name, {}));
    return result;
}
}

std::vector<Item> items() {
    return {
        {L"game-mode", L"Windows Game Mode", L"Включает встроенный игровой режим Windows.", L"Игры",
            true, true, false, false, false, [] { return std::vector{user(xbox, L"AutoGameModeEnabled", 1), user(xbox, L"AllowAutoGameMode", 1)}; }},
        {L"dvr", L"Фоновая запись Windows DVR", L"Отключает запись последних моментов игрового процесса.", L"Игры",
            true, true, false, false, false, [] { return std::vector{user(dvr, L"HistoricalCaptureEnabled", 0)}; }},
        {L"power", L"Ultimate Performance", L"Активирует схему питания. На ноутбуке может повышать расход батареи и нагрев.", L"Система",
            false, true, false, true, false, power},
        {L"storage-sense", L"Очистка временных файлов", L"Включает Storage Sense для временных файлов. Расписание управляется Windows.", L"Хранилище",
            false, false, false, true, false, [] {
                const W key = L"Software\\Policies\\Microsoft\\Windows\\StorageSense";
                return std::vector{machine(key, L"AllowStorageSenseGlobal", 1), machine(key, L"AllowStorageSenseTemporaryFilesCleanup", 1)};
            }},
        {L"startup-delay", L"Задержка автозапуска Explorer", L"Убирает отложенный запуск приложений при входе. Действие зависит от сборки Windows.", L"Система",
            false, true, true, false, false, [] { return std::vector{user(explorer + L"\\Serialize", L"StartupDelayInMSec", 0),
                user(explorer + L"\\Serialize", L"WaitForIdleState", 0)}; }},
        {L"hags", L"Hardware-Accelerated GPU Scheduling", L"Включает HAGS на совместимой видеокарте и драйвере. Применяется после перезагрузки.", L"Графика",
            false, true, true, true, false, [] {
                if (windowsBuild() < 19041) fail(L"HAGS требует Windows 10 2004 или новее.");
                if (!supportsHags()) fail(L"Драйвер ни одной видеокарты не сообщил поддержку HAGS.");
                return std::vector{machine(L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode", 2)};
            }},
        {L"effects", L"Визуальные эффекты Windows", L"Выключает анимацию окон, меню и элементов интерфейса.", L"Графика",
            false, true, false, false, false, [] { return std::vector{spi(SPI_GETANIMATION, 0),
                spi(SPI_GETCLIENTAREAANIMATION, 0), spi(SPI_GETMENUANIMATION, 0), spi(SPI_GETTOOLTIPANIMATION, 0),
                spi(SPI_GETCOMBOBOXANIMATION, 0), spi(SPI_GETLISTBOXSMOOTHSCROLLING, 0)}; }},
        {L"mouse", L"Ускорение мыши Windows", L"Выключает повышенную точность указателя. Raw Input включается самой игрой.", L"Ввод",
            false, true, false, false, false, mouse},
        {L"gamebar", L"Game Bar: запись и запуск", L"Отключает игровой захват и запуск Game Bar кнопкой геймпада.", L"Игры",
            true, true, true, false, false, [] { return std::vector{user(dvr, L"AppCaptureEnabled", 0),
                user(L"System\\GameConfigStore", L"GameDVR_Enabled", 0), user(xbox, L"UseNexusForGameBarEnabled", 0),
                user(xbox, L"ShowStartupPanel", 0)}; }},
        {L"delivery", L"Раздача обновлений Windows по P2P", L"Delivery Optimization скачивает по HTTP без обмена с другими ПК.", L"Сеть",
            true, true, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Microsoft\\Windows\\DeliveryOptimization",
                L"DODownloadMode", 0)}; }},
        {L"delivery-bandwidth", L"Лимит фоновой загрузки Windows", L"Ограничивает фоновые загрузки Delivery Optimization до 20% полосы. Помогает при одновременной игре и загрузке обновлений.", L"Сеть",
            false, false, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Microsoft\\Windows\\DeliveryOptimization",
                L"DOPercentageMaxBackgroundBandwidth", 20)}; }},
        {L"mmcss", L"Multimedia System Responsiveness", L"Снижает резерв MMCSS для фоновых задач до 10%. Проверяйте нагрузку и звук.", L"Система",
            false, false, true, true, false, [] { return std::vector{machine(mmcss, L"SystemResponsiveness", 10)}; }},
        {L"net-index", L"Network Throttling Index", L"Ставит 0xFFFFFFFF. Эффект старого параметра зависит от сборки и сетевого стека.", L"Сеть",
            false, false, true, true, true, [] { return std::vector{machine(mmcss, L"NetworkThrottlingIndex", 0xffffffff)}; }},
        {L"interrupt", L"Interrupt Moderation", L"Выключает группировку прерываний на поддерживаемых физических адаптерах. Возможна повышенная нагрузка CPU.", L"Сеть",
            false, false, true, true, true, [] { return disableAdapterFeatures(L"'*InterruptModeration'"); }},
        {L"network-rsc", L"Объединение входящих TCP-сегментов", L"Выключает RSC на совместимом адаптере для проверки задержки TCP. Возможна повышенная нагрузка CPU и снижение пропускной способности.", L"Сеть",
            false, false, true, true, true, [] { return disableAdapterFeatures(L"'*RscIPv4','*RscIPv6'"); }},
        {L"network-eee", L"Энергосбережение Ethernet (EEE)", L"Выключает IEEE 802.3az на совместимых проводных адаптерах. Может уменьшить задержку выхода линии из энергосбережения.", L"Сеть",
            false, false, true, true, true, [] { return disableAdapterFeatures(L"'*EEE'"); }},
        {L"timer", L"Таймер 1 мс для Light Tweeker", L"Запрашивает 1 мс до закрытия приложения. В современных Windows запрос действует для своего процесса.", L"Система"},
        {L"platform-clock", L"BCDEdit Platform Clock", L"Принудительно выбирает аппаратный таймер для диагностики. Требуется перезагрузка.", L"Загрузка",
            false, false, true, true, true, [] {
                if (managed(L"boot-defaults")) fail(L"Сначала восстановите предыдущую операцию BCD.");
                return std::vector{change(Kind::bcd, {}, L"useplatformclock", string(L"yes"))};
            }},
        {L"boot-info", L"Сведения при загрузке ПК", L"Устанавливает BCD sos для отображения сведений о драйверах при загрузке.", L"Загрузка",
            false, false, true, true, true, [] { return std::vector{change(Kind::bcd, {}, L"sos", string(L"yes"))}; }},
        {L"focus", L"Gaming Focus Mode", L"Отключает всплывающие уведомления Windows для текущей учётной записи.", L"Игры",
            false, true, false, false, false, [] { return std::vector{user(L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications",
                L"ToastEnabled", 0)}; }},
        {L"explorer", L"Оптимизация Проводника", L"Использует значки вместо эскизов. Может понадобиться повторный вход в систему.", L"Система",
            false, true, true, false, false, [] { return std::vector{user(explorer + L"\\Advanced", L"IconsOnly", 1)}; }},
        {L"xbox", L"Фоновые компоненты Xbox", L"Скрывает подсказки Xbox и запрещает фоновый запуск Xbox Game Bar через политику приложений.", L"Игры",
            false, false, true, true, false, [] {
                const W key = L"Software\\Policies\\Microsoft\\Windows\\AppPrivacy";
                return std::vector{user(xbox, L"GamePanelStartupTipIndex", 3),
                    change(Kind::machine, key, L"LetAppsRunInBackground_ForceDenyTheseApps",
                        [&] {
                            auto previous = read(Kind::machine, key, L"LetAppsRunInBackground_ForceDenyTheseApps");
                            if (previous.type && previous.type != REG_MULTI_SZ + 1) fail(L"Неизвестный формат политики Xbox.");
                            W names(previous.bytes.size() / sizeof(wchar_t), L'\0');
                            if (!previous.bytes.empty()) std::memcpy(names.data(), previous.bytes.data(), names.size() * sizeof(wchar_t));
                            while (!names.empty() && names.back() == L'\0') names.pop_back();
                            for (const auto app : {L"Microsoft.XboxGamingOverlay_8wekyb3d8bbwe", L"Microsoft.XboxGameOverlay_8wekyb3d8bbwe"}) {
                                if (names.find(app) == W::npos) {
                                    if (!names.empty()) names += L'\0';
                                    names += app;
                                }
                            }
                            names.append(2, L'\0');
                            const auto data = reinterpret_cast<const unsigned char*>(names.data());
                            return Value{REG_MULTI_SZ + 1, Bytes(data, data + names.size() * sizeof(wchar_t))};
                        }())};
            }},
        {L"suggestions", L"Рекомендации и промоконтент Windows", L"Выключает подсказки, предлагаемые приложения и рекламные рекомендации Windows.", L"Приватность",
            false, true, true, false, false, [] {
                const W key = L"Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager";
                return std::vector{user(key, L"SubscribedContent-338389Enabled", 0), user(key, L"SubscribedContent-338388Enabled", 0),
                    user(key, L"SilentInstalledAppsEnabled", 0), user(key, L"SystemPaneSuggestionsEnabled", 0)};
            }},
        {L"firefox", L"Телеметрия Firefox", L"Применяет официальную политику DisableTelemetry. Перезапустите браузер.", L"Приватность",
            false, true, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Mozilla\\Firefox", L"DisableTelemetry", 1)}; }},
        {L"wer", L"Windows Error Reporting", L"Запрещает передачу отчётов о сбоях через политику Windows.", L"Приватность",
            false, true, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Microsoft\\Windows\\Windows Error Reporting",
                L"Disabled", 1)}; }},
        {L"wu-drivers", L"Драйверы через Windows Update", L"Исключает пакеты драйверов из обычных обновлений качества.", L"Система",
            false, false, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate",
                L"ExcludeWUDriversInQualityUpdate", 1)}; }},
        {L"menu-delay", L"Задержка меню Проводника", L"Устанавливает задержку классических подменю Windows в 100 мс.", L"Ввод",
            false, true, false, false, false, [] { return std::vector{spi(SPI_GETMENUSHOWDELAY, 100)}; }},
        {L"ad-id", L"Рекламный ID и отслеживание приложений", L"Отключает рекламный идентификатор и учёт запуска приложений для рекомендаций.", L"Приватность",
            false, true, false, false, false, [] { return std::vector{user(L"Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo",
                L"Enabled", 0), user(explorer + L"\\Advanced", L"Start_TrackProgs", 0)}; }},
        {L"gpu", L"Высокопроизводительная видеокарта", L"Выбирает High Performance в Windows для найденных Fortnite и CS2.", L"Графика",
            true, true, false, false, false, gpuPreferences},
        {L"windowed", L"Оптимизация игр в окне Windows 11", L"Включает оптимизацию оконного и безрамочного режимов для совместимых игр DX10/DX11.", L"Графика",
            false, true, false, false, false, windowed},
        {L"chrome", L"Фоновый режим Chrome", L"Запрещает работу приложений Chrome после закрытия браузера. Перезапустите Chrome.", L"Приватность",
            false, true, false, true, false, [] { return std::vector{machine(L"SOFTWARE\\Policies\\Google\\Chrome", L"BackgroundModeEnabled", 0)}; }},
        {L"edge-background", L"Фоновые процессы Microsoft Edge", L"Выключает фоновый режим и Startup Boost. Edge освобождает ресурсы после закрытия окон.", L"Система",
            false, false, false, true, false, [] {
                const W key = L"SOFTWARE\\Policies\\Microsoft\\Edge";
                return std::vector{machine(key, L"BackgroundModeEnabled", 0), machine(key, L"StartupBoostEnabled", 0)};
            }},
        {L"widgets-background", L"Кнопка виджетов Windows 11", L"Скрывает кнопку виджетов с панели задач текущего пользователя. Панель остаётся доступна по Win+W. Может потребоваться повторный вход.", L"Система",
            false, false, false, false, false, [] {
                if (windowsBuild() < 22000) fail(L"Требуется Windows 11.");
                const W key = explorer + L"\\Advanced";
                auto current = change(Kind::user, key + L"\\TaskbarDa", L"SystemSettings_DesktopTaskbar_Da", string(L"0"));
                if (current.before.type) return std::vector{std::move(current)};
                const auto legacy = read(Kind::user, key, L"TaskbarDa");
                if (legacy.type == REG_DWORD + 1) return std::vector{user(key, L"TaskbarDa", 0)};
                return std::vector{std::move(current)};
            }},
        {L"foreground", L"Приоритет игры на переднем плане", L"Пока открыт Light Tweeker, поднимает приоритет активного Fortnite или CS2 до Above Normal.", L"Игры"},
        {L"game-qos", L"Игровой режим CPU без EcoQoS", L"На время игры отключает экономию частоты CPU для активного процесса CS2 или Fortnite. Light Tweeker должен оставаться открытым.", L"Игры"},
        {L"dns", L"Сброс DNS и диагностика сети", L"Очищает DNS-кэш и проверяет разрешение www.microsoft.com.", L"Сеть",
            false, false, false, true, false, {}, [] {
                const auto flush = checked(run(systemExe(L"ipconfig.exe"), L"/flushdns"));
                return flush + L"\r\n\r\n" + checked(powershell(L"Resolve-DnsName www.microsoft.com -DnsOnly | Format-Table -AutoSize | Out-String"));
            }},
        {L"storage-io", L"Оптимизация диска", L"Запускает штатную оптимизацию системного тома Windows, включая TRIM для SSD.", L"Хранилище",
            false, false, false, true, true, {}, [] {
                auto drive = env(L"SystemDrive");
                if (drive.size() != 2 || drive[1] != L':') fail(L"Системный том не определён.");
                return checked(run(systemExe(L"defrag.exe"), quote(drive) + L" /O /U", INFINITE));
            }},
        {L"drivers", L"Проверка драйверов", L"Показывает устройства с ошибками и версии драйверов графики, сети, звука и накопителей.", L"Система",
            false, false, false, false, false, {}, script(
                L"pnputil /enum-devices /problem; Get-CimInstance Win32_PnPSignedDriver | Where-Object DeviceClass -in DISPLAY,NET,MEDIA,DISKDRIVE,SCSIADAPTER | "
                L"Select-Object DeviceName,DriverVersion,DriverProviderName | Format-Table -AutoSize | Out-String")},
        {L"driver-updates", L"Доступные обновления драйверов", L"Открывает список необязательных обновлений в Windows Update.", L"Система",
            false, false, false, false, false, {}, settings(L"ms-settings:windowsupdate-optionalupdates")},
        {L"memory-diag", L"Диагностика оперативной памяти", L"Открывает Windows Memory Diagnostic для проверки ОЗУ при перезагрузке.", L"Система",
            false, false, false, false, false, {}, [] { launch(systemExe(L"mdsched.exe")); return L"Открыта диагностика памяти Windows."; }},
        {L"network-audit", L"Аудит сетевых функций", L"Показывает TCP Auto-Tuning, SMBv1 и настройки Interrupt Moderation.", L"Сеть",
            false, false, false, true, false, {}, script(
                L"netsh int tcp show global; Get-WindowsOptionalFeature -Online -FeatureName SMB1Protocol | Select-Object FeatureName,State | Out-String; "
                L"Get-NetAdapterAdvancedProperty -Name '*' -RegistryKeyword '*InterruptModeration' -ErrorAction SilentlyContinue | "
                L"Select-Object Name,DisplayValue | Format-Table -AutoSize | Out-String")},
        {L"network-latency", L"Пинг, джиттер и потери", L"Измеряет задержку до локального шлюза и до 1.1.1.1 отдельно. Результат показывает отклик этих узлов.", L"Сеть",
            false, false, false, false, false, {}, script(
                L"$gateway=Get-NetIPConfiguration | Where-Object { $_.IPv4DefaultGateway -and $_.NetAdapter.Status -eq 'Up' } | "
                L"Sort-Object { $_.IPv4DefaultGateway.RouteMetric + $_.NetIPv4Interface.InterfaceMetric } | Select-Object -First 1; "
                L"$targets=@('1.1.1.1'); if ($gateway) { $targets=@($gateway.IPv4DefaultGateway.NextHop | Select-Object -First 1) + $targets }; "
                L"$ping=New-Object System.Net.NetworkInformation.Ping; try { foreach ($target in $targets) { "
                L"$times=@(); $jitter=@(); $last=$null; for ($i=0; $i -lt 12; $i++) { "
                L"try { $r=$ping.Send($target,700) } catch { $r=$null }; if ($r -and $r.Status -eq 'Success') { "
                L"$n=$r.RoundtripTime; $times+=$n; if ($null -ne $last) { $jitter+=[Math]::Abs($n-$last) }; $last=$n "
                L"} else { $last=$null }; Start-Sleep -Milliseconds 80 }; "
                L"$loss=[math]::Round((12-$times.Count)*100/12,1); $avg='—'; $max='—'; $j='—'; "
                L"if ($times.Count) { $s=$times | Measure-Object -Average -Maximum; $avg=[math]::Round($s.Average,1); $max=$s.Maximum }; "
                L"if ($jitter.Count) { $j=[math]::Round(($jitter | Measure-Object -Average).Average,1) }; "
                L"'{0} — средний {1} мс, максимум {2} мс, джиттер {3} мс, потери {4}%' -f $target,$avg,$max,$j,$loss "
                L"} } finally { $ping.Dispose() }")},
        {L"system-clock", L"Системное время и разрешение таймера", L"Измеряет частоту QPC и показывает текущий системный период.", L"Система",
            false, false, false, false, false, {}, timerReport},
        {L"bcd-audit", L"Диагностика загрузки и таймеров BCD", L"Показывает параметры фактически загруженной Windows.", L"Загрузка",
            false, false, false, true, false, {}, command(L"bcdedit.exe", L"/enum {current} /v")},
        {L"boot-defaults", L"Сброс таймеров BCD", L"Удаляет явные overrides Platform Clock, Platform Tick и Dynamic Tick с возможностью отката.", L"Загрузка",
            false, false, true, true, true, bcdDefaults},
        {L"audio", L"Задержка и устройство воспроизведения", L"Показывает период аудиодвижка, формат микшера и состояние аудиоустройств.", L"Ввод",
            false, false, false, false, false, {}, audioReport},
        {L"display-rate", L"Диагностика частоты экрана", L"Показывает текущую и максимальную частоту для разрешения каждого активного экрана.", L"Графика",
            false, false, false, false, false, {}, displayReport},
        {L"display-settings", L"Дополнительные параметры дисплея", L"Открывает выбор частоты экрана в Windows.", L"Графика",
            false, false, false, false, false, {}, settings(L"ms-settings:display-advanced")},
        {L"defender", L"Диагностика Microsoft Defender", L"Показывает статус защиты и команды официального Performance Analyzer.", L"Система",
            false, false, false, true, false, {}, script(
                L"Get-MpComputerStatus | Select-Object AntivirusEnabled,RealTimeProtectionEnabled,AMRunningMode,AntivirusSignatureLastUpdated | Format-List | Out-String; "
                L"try { Get-MpPreference | Select-Object ScanAvgCPULoadFactor,ScanScheduleDay,ScanScheduleTime | Format-List | Out-String } "
                L"catch { 'Параметры сканирования сейчас недоступны.' }; "
                L"'Трассировка нагрузки из PowerShell с правами администратора'; "
                L"'New-MpPerformanceRecording -RecordTo $env:TEMP\\light-tweeker-defender.etl'; "
                L"'После воспроизведения просадки завершите запись клавишей Enter.'; "
                L"'Get-MpPerformanceReport -Path $env:TEMP\\light-tweeker-defender.etl -TopProcesses 10 -TopFiles 10'")},
        {L"storage-settings", L"Параметры очистки Windows", L"Открывает расписание Storage Sense и просмотр объёма временных файлов.", L"Хранилище",
            false, false, false, false, false, {}, settings(L"ms-settings:storagesense")},
    };
}
}
