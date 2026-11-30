#include "engine.hpp"
#include <nvapi.h>
#include <NvApiDriverSettings.h>
#include <algorithm>
#include <regex>
#include <sstream>

namespace fp {
namespace {
struct Field { std::string section, key, value; bool insert = false; };
using Fields = std::vector<Field>;
const std::vector<W> fortExes{L"fortniteclient-win64-shipping.exe", L"fortniteclient-win64-shipping_eac_eos.exe",
    L"fortniteclient-win64-shipping_be.exe"};

Fields fields(const W& id, GamePreset preset = GamePreset::maximumFps,
              FortniteRenderer renderer = FortniteRenderer::performance, bool reflex = false, unsigned fpsLimit = 0) {
    const bool quality = preset == GamePreset::clarity;
    if (id == L"fortnite") {
        const std::string settings = "[/Script/FortniteGame.FortGameUserSettings]";
        Fields result{
            {"[D3DRHIPreference]", "PreferredRHI", "dx12", true},
            {"[D3DRHIPreference]", "PreferredFeatureLevel", renderer == FortniteRenderer::directX12 ? "sm6" : "es31", true},
            {settings, "bUseVSync", "False", true},
            {settings, "FrameRateLimit", std::to_string(fpsLimit) + ".000000", true},
            {settings, "bShowFPS", "True", true},
            {settings, "bMotionBlur", "False"},
            {settings, "bUseNanite", "False"},
            {settings, "bRayTracing", "False"},
            {settings, "bUseHardwareRayTracing", "False"},
            {settings, "MeshQuality", quality ? "1" : "0"},
            {settings, "bUseHighQualityMeshes", quality ? "True" : "False"},
            {settings, "LowInputLatencyModeIsEnabled", "True"}
        };
        if (reflex) result.push_back({settings, "LatencyTweak2", quality ? "1" : "2"});
        for (const auto key : {"Shadow", "GlobalIllumination", "Reflection",
                "PostProcess", "Effects", "Foliage", "Shading", "Landscape"})
            result.push_back({"[ScalabilityGroups]", std::string("sg.") + key + "Quality", "0", true});
        result.push_back({"[ScalabilityGroups]", "sg.ViewDistanceQuality", quality ? "2" : "0", true});
        result.push_back({"[ScalabilityGroups]", "sg.TextureQuality", quality ? "1" : "0", true});
        return result;
    }
    if (id == L"cs2-fps") return {{"", "fps_max", std::to_string(fpsLimit)}, {"", "r_player_visibility_mode", "1"}};
    Fields result{
        {"", "setting.mat_vsync", "0", true}, {"", "setting.msaa_samples", quality ? "2" : "0", true},
        {"", "setting.r_csgo_cmaa_enable", "0", true}, {"", "setting.shaderquality", "0"},
        {"", "setting.r_texturefilteringquality", quality ? "3" : "0"},
        {"", "setting.videocfg_shadow_quality", quality ? "1" : "0"},
        {"", "setting.videocfg_dynamic_shadows", quality ? "1" : "0"},
        {"", "setting.videocfg_texture_detail", quality ? "1" : "0"},
        {"", "setting.videocfg_particle_detail", "0"}, {"", "setting.videocfg_ao_detail", "0"},
        {"", "setting.videocfg_parallax_detail", "0"},
        {"", "setting.videocfg_fsr_detail", "0"}, {"", "setting.r_csgo_fsr_upsample", "0"},
        {"", "setting.mat_viewportscale", "1.000000"}
    };
    if (reflex) result.push_back({"", "setting.r_low_latency", quality ? "1" : "2"});
    return result;
}
Fields legacyDisplayFields(const W& id) {
    if (id == L"fortnite") {
        const std::string settings = "[/Script/FortniteGame.FortGameUserSettings]";
        return {{settings, "FullscreenMode", "0"}, {settings, "LastConfirmedFullscreenMode", "0"},
            {settings, "PreferredFullscreenMode", "0"}, {"[ScalabilityGroups]", "sg.AntiAliasingQuality", ""}};
    }
    if (id == L"cs2") return {{"", "setting.fullscreen", "1"}, {"", "setting.nowindowborder", "0"},
        {"", "setting.videocfg_hdr_detail", "0"}};
    return {};
}
Fields managedFields(const W& id) {
    auto result = fields(id, GamePreset::maximumFps, FortniteRenderer::performance, true);
    const auto legacy = legacyDisplayFields(id);
    result.insert(result.end(), legacy.begin(), legacy.end());
    return result;
}

std::string strip(const std::string& line) {
    const auto start = line.find_first_not_of(" \t\r");
    return start == std::string::npos ? std::string{} : line.substr(start, line.find_last_not_of(" \t\r") + 1 - start);
}

struct Config {
    std::vector<std::string> lines;
    std::string newline = "\n";
    bool bom = false, trailing = false;
    explicit Config(const Bytes& bytes) {
        if (bytes.size() >= 2 && ((bytes[0] == 255 && bytes[1] == 254) || (bytes[0] == 254 && bytes[1] == 255)))
            fail(L"Этот конфиг сохранён в неподдерживаемой кодировке UTF-16.");
        std::string text(bytes.begin(), bytes.end());
        if (text.starts_with("\xef\xbb\xbf")) { bom = true; text.erase(0, 3); }
        trailing = !text.empty() && text.back() == '\n';
        if (text.find("\r\n") != std::string::npos) newline = "\r\n";
        std::istringstream input(text);
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
    }
    struct Place { size_t line, begin, end; };
    std::optional<Place> find(const Field& field) const {
        std::string section;
        std::optional<Place> result;
        for (size_t i = 0; i < lines.size(); ++i) {
            const auto& line = lines[i];
            const auto clean = strip(line);
            if (clean.starts_with("[")) section = clean;
            if (section != field.section) continue;
            size_t begin = 0, end = 0;
            if (!field.section.empty()) {
                const auto eq = line.find('=');
                if (eq == std::string::npos || strip(line.substr(0, eq)) != field.key) continue;
                begin = eq + 1;
                end = line.size();
            } else {
                const auto key = "\"" + field.key + "\"";
                if (!clean.starts_with(key)) continue;
                auto value = line.find('"', line.find(key) + key.size());
                if (value == std::string::npos) fail(L"Не распознано поле CS2.");
                begin = value + 1;
                end = line.find('"', begin);
                if (end == std::string::npos) fail(L"Не распознано значение CS2.");
            }
            if (result) fail(L"Конфиг содержит повторяющееся поле: " + utf8(field.key));
            result = Place{i, begin, end};
        }
        return result;
    }
    std::optional<std::string> get(const Field& field) const {
        const auto pos = find(field);
        if (!pos) return std::nullopt;
        return lines[pos->line].substr(pos->begin, pos->end - pos->begin);
    }
    void set(const Field& field, const std::optional<std::string>& value) {
        const auto pos = find(field);
        if (pos && value) lines[pos->line].replace(pos->begin, pos->end - pos->begin, *value);
        else if (pos) lines.erase(lines.begin() + pos->line);
        else if (value && field.section.empty() && field.insert) {
            const auto end = std::find_if(lines.rbegin(), lines.rend(), [](const auto& line) { return strip(line) == "}"; });
            if (end == lines.rend()) fail(L"Не найден конец видеофайла CS2.");
            lines.insert(end.base() - 1, "\t\"" + field.key + "\"\t\t\"" + *value + "\"");
        } else if (value && !field.section.empty()) {
            const auto section = std::find_if(lines.begin(), lines.end(), [&](const auto& line) {
                return strip(line) == field.section;
            });
            if (section == lines.end()) {
                if (!lines.empty() && !lines.back().empty()) lines.emplace_back();
                lines.push_back(field.section);
                lines.push_back(field.key + "=" + *value);
            } else {
                lines.insert(section + 1, field.key + "=" + *value);
            }
        }
    }
    Bytes save() const {
        std::string text = bom ? "\xef\xbb\xbf" : "";
        for (size_t i = 0; i < lines.size(); ++i) {
            text += lines[i];
            if (i + 1 < lines.size() || trailing) text += newline;
        }
        return Bytes(text.begin(), text.end());
    }
};

std::string contents(const fs::path& path) {
    const auto bytes = readFile(path);
    return {bytes.begin(), bytes.end()};
}
W unescape(const std::string& input) {
    std::string result;
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 1 < input.size() && (input[i + 1] == '\\' || input[i + 1] == '/')) ++i;
        result += input[i];
    }
    return utf8(result);
}
fs::path steamRoot() {
    auto root = str(read(Kind::user, L"Software\\Valve\\Steam", L"SteamPath"));
    if (root.empty()) root = (fs::path(env(L"ProgramFiles(x86)")) / L"Steam").wstring();
    return fs::path(root);
}
fs::path csExe(const fs::path& steam) {
    std::vector<fs::path> locations{steam};
    const auto libraries = steam / L"steamapps/libraryfolders.vdf";
    if (fs::is_regular_file(libraries)) {
        const auto vdf = contents(libraries);
        const std::regex path("\"path\"\\s+\"([^\"]+)\"");
        for (auto it = std::sregex_iterator(vdf.begin(), vdf.end(), path); it != std::sregex_iterator(); ++it)
            locations.emplace_back(unescape((*it)[1].str()));
    }
    for (const auto& location : locations) {
        auto exe = location / L"steamapps/common/Counter-Strike Global Offensive/game/bin/win64/cs2.exe";
        if (fs::is_regular_file(exe)) return fs::absolute(exe).lexically_normal().make_preferred();
    }
    return {};
}
fs::path fortExe() {
    const auto manifests = fs::path(env(L"ProgramData")) / L"Epic/EpicGamesLauncher/Data/Manifests";
    if (fs::is_directory(manifests)) {
        const std::regex app("\"AppName\"\\s*:\\s*\"Fortnite\"", std::regex::icase);
        const std::regex location("\"InstallLocation\"\\s*:\\s*\"([^\"]+)\"");
        for (const auto& entry : fs::directory_iterator(manifests, fs::directory_options::skip_permission_denied)) {
            if (entry.path().extension() != L".item") continue;
            const auto json = contents(entry.path());
            std::smatch match;
            if (!std::regex_search(json, app) || !std::regex_search(json, match, location)) continue;
            auto exe = fs::path(unescape(match[1].str())) / L"FortniteGame/Binaries/Win64/FortniteClient-Win64-Shipping.exe";
            if (fs::is_regular_file(exe)) return fs::absolute(exe).lexically_normal().make_preferred();
        }
    }
    auto exe = fs::path(env(L"ProgramFiles")) / L"Epic Games/Fortnite/FortniteGame/Binaries/Win64/FortniteClient-Win64-Shipping.exe";
    return fs::is_regular_file(exe) ? exe.make_preferred() : fs::path{};
}

void nvCheck(NvAPI_Status status) {
    if (status == NVAPI_OK) return;
    NvAPI_ShortString text{};
    NvAPI_GetErrorMessage(status, text);
    fail(L"NVIDIA DRS — " + utf8(text));
}
template <size_t N> void nvString(NvU16 (&destination)[N], const W& value) {
    if (value.size() >= N) fail(L"Имя профиля NVIDIA слишком длинное.");
    std::copy(value.begin(), value.end(), destination);
}
template <size_t N> W nvText(const NvU16 (&source)[N]) {
    return W(source, std::find(source, source + N, 0));
}
struct Session {
    NvDRSSessionHandle handle = nullptr;
    Session() {
        nvCheck(NvAPI_Initialize());
        nvCheck(NvAPI_DRS_CreateSession(&handle));
        const auto result = NvAPI_DRS_LoadSettings(handle);
        if (result != NVAPI_OK) { NvAPI_DRS_DestroySession(handle); nvCheck(result); }
    }
    ~Session() { if (handle) NvAPI_DRS_DestroySession(handle); }
    Session(const Session&) = delete;
    NvDRSProfileHandle find(const W& exe) const {
        NvAPI_UnicodeString name{};
        nvString(name, exe);
        NVDRS_APPLICATION app{NVDRS_APPLICATION_VER};
        NvDRSProfileHandle profile = nullptr;
        const auto status = NvAPI_DRS_FindApplicationByName(handle, name, &profile, &app);
        if (status == NVAPI_EXECUTABLE_NOT_FOUND || status == NVAPI_PROFILE_NOT_FOUND) return nullptr;
        nvCheck(status);
        NvDRSProfileHandle base = nullptr;
        nvCheck(NvAPI_DRS_GetBaseProfile(handle, &base));
        if (profile == base) fail(L"NVIDIA вернула глобальный профиль для игры.");
        return profile;
    }
};
W profileName(const W& exe) { return L"FramePilot — " + exe; }
}

GameConfig game(const W& id) {
    if (id == L"fortnite") {
        GameConfig game{id, L"Fortnite", fortExes.front(), {}, fortExe()};
        auto path = fs::path(env(L"LOCALAPPDATA")) / L"FortniteGame/Saved/Config/WindowsClient/GameUserSettings.ini";
        if (fs::is_regular_file(path)) {
            game.configs.push_back(path);
            try {
                Config ini(read(Kind::file, path.wstring()).bytes);
                const auto level = lower(utf8(ini.get({"[D3DRHIPreference]", "PreferredFeatureLevel", {}}).value_or("")));
                if (level == L"es31") game.renderer = L"Performance";
                else if (level == L"sm6") game.renderer = L"DirectX 12";
            } catch (...) {}
        }
        return game;
    }
    const fs::path steam = steamRoot();
    GameConfig game{id, L"Counter-Strike 2", L"cs2.exe", {}, csExe(steam)};
    const auto userdata = steam / L"userdata";
    if (!fs::is_directory(userdata)) return game;
    const auto user = read(Kind::user, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser");
    if (user.type == REG_DWORD + 1 && number(user)) {
        auto active = userdata / std::to_wstring(number(user)) / L"730/local/cfg/cs2_video.txt";
        if (fs::is_regular_file(active)) game.configs.push_back(active);
        return game;
    }
    for (const auto& entry : fs::directory_iterator(userdata, fs::directory_options::skip_permission_denied)) {
        const auto idText = entry.path().filename().wstring();
        if (idText.empty() || idText.find_first_not_of(L"0123456789") != W::npos) continue;
        auto path = entry.path() / L"730/local/cfg/cs2_video.txt";
        if (fs::is_regular_file(path)) game.configs.push_back(path);
    }
    std::sort(game.configs.begin(), game.configs.end());
    return game;
}
W fortniteFlags(FortniteRenderer renderer) {
    return renderer == FortniteRenderer::directX12 ? L"-d3d12 -sm6" : L"-d3d12 -FeatureLevelEs31";
}
std::vector<Change> gameChanges(const GameConfig& game, const fs::path& path, GamePreset preset, FortniteRenderer renderer, unsigned fpsLimit) {
    if (!game.exe.empty() && running(game.id == L"fortnite" ? fortExes : std::vector<W>{game.exe}))
        fail(L"Закройте игру и повторите.");
    auto before = read(Kind::file, path.wstring());
    if (!before.type) fail(L"Конфиг игры не найден. Запустите игру один раз и закройте её.");
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY))
        fail(L"У конфига включено «Только чтение». Снимите этот флажок в свойствах файла и повторите.");
    Config config(before.bytes);
    if (game.id == L"cs2" && std::none_of(config.lines.begin(), config.lines.end(), [](const auto& line) {
            return strip(line) == "\"video.cfg\"";
        }))
        fail(L"Формат файла CS2 не распознан.");
    if (game.id == L"fortnite" && std::none_of(config.lines.begin(), config.lines.end(), [](const auto& line) {
            return strip(line) == "[/Script/FortniteGame.FortGameUserSettings]";
        }))
        fail(L"Формат файла Fortnite не распознан.");
    const auto legacy = legacyDisplayFields(game.id);
    const Change target{Kind::file, path.wstring(), game.id, {}, {}};
    const auto saved = savedChange(game.id, target);
    if (saved) {
        const Config original(saved->before.bytes), last(saved->after.bytes);
        for (const auto& field : legacy) {
            const auto initial = original.get(field), applied = last.get(field);
            if (initial != applied && config.get(field) == applied &&
                (field.value.empty() || applied == field.value)) config.set(field, initial);
        }
    }
    if (game.id == L"cs2") {
        const Field hdr{"", "setting.videocfg_hdr_detail", "0"};
        // Older FramePilot builds wrote 0. Use the game's Quality value if no valid backup could repair it.
        if (config.get(hdr) == hdr.value) config.set(hdr, "-1");
    }
    for (const auto& field : fields(game.id, preset, renderer, nvidiaAvailable(), fpsLimit))
        if (field.insert || config.get(field)) config.set(field, field.value);
    std::vector<Change> result{{Kind::file, path.wstring(), game.id, std::move(before), fileValue(config.save())}};
    if (game.id == L"cs2") {
        const auto machinePath = path.parent_path() / L"cs2_machine_convars.vcfg";
        auto machine = read(Kind::file, machinePath.wstring());
        if (machine.type) {
            Config convars(machine.bytes);
            if (fpsLimit && !convars.get({"", "fps_max", {}}))
                fail(L"CS2 не сохранила лимит в конфиге. Задайте лимит в игре один раз либо выберите «Без лимита».");
            for (const auto& field : fields(L"cs2-fps", preset, renderer, false, fpsLimit))
                if (convars.get(field)) convars.set(field, field.value);
            auto updated = convars.save();
            if (updated != machine.bytes)
                result.push_back({Kind::file, machinePath.wstring(), L"cs2-fps", std::move(machine), fileValue(std::move(updated))});
        } else if (fpsLimit) fail(L"Файл лимита FPS CS2 не найден. Запустите игру один раз и закройте её.");
    }
    return result;
}

bool validGameChange(const W& id, const Change& change) {
    if (change.kind != Kind::file || change.before.type != 1 || change.after.type != 1) return false;
    const fs::path path(change.key);
    if (!path.is_absolute() || change.key.find(L'\0') != W::npos) return false;
    const auto normalized = path.lexically_normal();
    const auto expected = [](fs::path path) { return lower(path.lexically_normal().make_preferred().wstring()); };
    if (id == L"fortnite") {
        const auto config = fs::path(env(L"LOCALAPPDATA")) / L"FortniteGame/Saved/Config/WindowsClient/GameUserSettings.ini";
        return change.name == id && expected(normalized) == expected(config);
    }
    if (id != L"cs2") return false;
    const auto filename = change.name == L"cs2" ? L"cs2_video.txt" :
        change.name == L"cs2-fps" ? L"cs2_machine_convars.vcfg" : L"";
    const auto account = normalized.parent_path().parent_path().parent_path().parent_path();
    const auto accountId = account.filename().wstring();
    if (accountId.empty() || accountId.find_first_not_of(L"0123456789") != W::npos || !*filename) return false;
    const auto config = fs::absolute(steamRoot()) / L"userdata" / accountId / L"730/local/cfg" / filename;
    return expected(normalized) == expected(config);
}

std::optional<Bytes> restoreGameFile(const Change& c, const Bytes& bytes) {
    if (c.name != L"cs2" && c.name != L"cs2-fps" && c.name != L"fortnite") return std::nullopt;
    Config before(c.before.bytes), after(c.after.bytes), current(bytes);
    const auto previous = c.previous ? std::optional<Config>(Config(c.previous->bytes)) : std::nullopt;
    for (const auto& field : managedFields(c.name)) {
        const auto initial = before.get(field), applied = after.get(field), latest = current.get(field);
        if ((initial != applied && latest == applied) ||
            (previous && initial != previous->get(field) && latest == previous->get(field))) current.set(field, initial);
    }
    return current.save();
}
bool gameFieldsMatch(const Change& c, const Bytes& bytes) {
    if (c.name != L"cs2" && c.name != L"cs2-fps" && c.name != L"fortnite") return false;
    Config before(c.before.bytes), after(c.after.bytes), current(bytes);
    for (const auto& field : managedFields(c.name)) {
        const auto desired = after.get(field);
        if (before.get(field) != desired && current.get(field) != desired) return false;
    }
    return true;
}
std::vector<Change> gpuPreferences() {
    std::vector<Change> changes;
    for (const auto id : {L"fortnite", L"cs2"}) {
        auto entry = game(id);
        if (entry.executable.empty()) continue;
        const W key = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
        const auto name = entry.executable.wstring();
        auto existing = read(Kind::user, key, name);
        auto text = str(existing);
        W value = L"GpuPreference=2;";
        for (size_t start = 0; start < text.size();) {
            const auto end = text.find(L';', start);
            auto field = text.substr(start, end == W::npos ? end : end - start);
            if (!field.empty() && !lower(field).starts_with(L"gpupreference=")) value += field + L";";
            if (end == W::npos) break;
            start = end + 1;
        }
        changes.push_back({Kind::user, key, name, std::move(existing), string(value)});
    }
    if (changes.empty()) fail(L"Исполняемые файлы Fortnite и CS2 не найдены в библиотеках.");
    return changes;
}

bool nvidiaAvailable() { return NvAPI_Initialize() == NVAPI_OK; }
Value nvidiaProfileRead(const W& exe) {
    Session session;
    const auto profile = session.find(exe);
    if (!profile) return {};
    NVDRS_PROFILE info{NVDRS_PROFILE_VER};
    nvCheck(NvAPI_DRS_GetProfileInfo(session.handle, profile, &info));
    return profileName(exe) == nvText(info.profileName) ? dword(1) : dword(2);
}
void nvidiaProfileWrite(const W& exe, const Value& desired) {
    Session session;
    const auto profile = session.find(exe);
    if (desired.type) {
        if (profile) fail(L"Профиль NVIDIA уже существует.");
        NVDRS_PROFILE info{NVDRS_PROFILE_VER};
        nvString(info.profileName, profileName(exe));
        NvDRSProfileHandle own = nullptr;
        nvCheck(NvAPI_DRS_CreateProfile(session.handle, &info, &own));
        NVDRS_APPLICATION app{NVDRS_APPLICATION_VER};
        nvString(app.appName, exe);
        nvCheck(NvAPI_DRS_CreateApplication(session.handle, own, &app));
    } else if (profile) {
        NVDRS_PROFILE info{NVDRS_PROFILE_VER};
        nvCheck(NvAPI_DRS_GetProfileInfo(session.handle, profile, &info));
        if (profileName(exe) != nvText(info.profileName) || info.numOfApps != 1 || info.numOfSettings != 0)
            fail(L"Профиль NVIDIA содержит изменения за пределами FramePilot.");
        nvCheck(NvAPI_DRS_DeleteProfile(session.handle, profile));
    }
    nvCheck(NvAPI_DRS_SaveSettings(session.handle));
}
Value nvidiaRead(const W& exe, const W& setting) {
    Session session;
    const auto profile = session.find(exe);
    if (!profile) return {};
    NVDRS_SETTING value{NVDRS_SETTING_VER};
    const auto result = NvAPI_DRS_GetSetting(session.handle, profile, std::stoul(setting), &value);
    if (result == NVAPI_SETTING_NOT_FOUND) return {};
    nvCheck(result);
    if (value.settingLocation != NVDRS_CURRENT_PROFILE_LOCATION || value.isCurrentPredefined) return {};
    if (value.settingType != NVDRS_DWORD_TYPE) fail(L"Неожиданный тип параметра NVIDIA.");
    return dword(value.u32CurrentValue);
}
void nvidiaWrite(const W& exe, const W& setting, const Value& desired) {
    Session session;
    const auto profile = session.find(exe);
    if (!profile) fail(L"Профиль NVIDIA для игры не найден.");
    const auto id = std::stoul(setting);
    if (desired.type) {
        NVDRS_SETTING value{NVDRS_SETTING_VER};
        value.settingId = id;
        value.settingType = NVDRS_DWORD_TYPE;
        value.u32CurrentValue = number(desired);
        nvCheck(NvAPI_DRS_SetSetting(session.handle, profile, &value));
    } else {
        NVDRS_SETTING current{NVDRS_SETTING_VER};
        nvCheck(NvAPI_DRS_GetSetting(session.handle, profile, id, &current));
        nvCheck(current.isPredefinedValid ? NvAPI_DRS_RestoreProfileDefaultSetting(session.handle, profile, id)
            : NvAPI_DRS_DeleteProfileSetting(session.handle, profile, id));
    }
    nvCheck(NvAPI_DRS_SaveSettings(session.handle));
}
W nvidiaPlan(const GameConfig& game, bool maximum) {
    const auto journal = game.id + L"-nvidia";
    if (!nvidiaAvailable()) fail(L"Драйвер NVIDIA с поддержкой NVAPI недоступен.");
    std::vector<Change> edits;
    auto existing = nvidiaProfileRead(game.exe);
    if (!existing.type) edits.push_back({Kind::nvidiaProfile, game.exe, {}, {}, dword(1)});
    const auto add = [&](DWORD key, DWORD value, bool always) {
        auto edit = change(Kind::nvidia, game.exe, std::to_wstring(key), dword(value));
        if (!always && !maximum) edit.after = previousSettingOrCurrent(journal, edit);
        edits.push_back(std::move(edit));
    };
    add(PREFERRED_PSTATE_ID, PREFERRED_PSTATE_PREFER_MAX, false);
    add(QUALITY_ENHANCEMENTS_ID, QUALITY_ENHANCEMENTS_HIGHPERFORMANCE, false);
    add(REFRESH_RATE_OVERRIDE_ID, REFRESH_RATE_OVERRIDE_HIGHEST_AVAILABLE, false);
    add(VSYNCMODE_ID, maximum ? VSYNCMODE_FORCEOFF : VSYNCMODE_PASSIVE, true);
    applyChanges(journal, edits, true);
    return maximum ? L"NVIDIA: приоритет производительности, максимальная частота и VSync выкл."
                   : L"NVIDIA: синхронизацией управляет игра.";
}
W gameName(const W& exe) {
    const auto name = lower(exe);
    if (name == L"cs2.exe") return L"CS2";
    if (std::find(fortExes.begin(), fortExes.end(), name) != fortExes.end()) return L"Fortnite";
    return {};
}

void gameSelfTest(const fs::path& directory) {
    const auto bytes = [](const std::string& text) { return Bytes(text.begin(), text.end()); };
    const auto check = [](bool ok, const wchar_t* label) { if (!ok) fail(label); };
    const auto ini = directory / L"GameUserSettings.ini";
    const auto cs = directory / L"cs2_video.txt";
    const auto convars = directory / L"cs2_machine_convars.vcfg";
    const auto input = bytes("\xef\xbb\xbf[/Script/FortniteGame.FortGameUserSettings]\r\n"
        "bUseVSync=True\r\nPotentiallyUpscaledResolutionQuality=82.000000\r\n"
        "DisplayGamma=2.200000\r\nbUseHDRDisplayOutput=False\r\nFullscreenMode=1\r\n"
        "NeverUpscaledResolutionQuality=73.000000\r\nResolutionSizeX=2560\r\n"
        "[ScalabilityGroups]\r\nsg.ResolutionQuality=73\r\nsg.ShadowQuality=3\r\n"
        "[D3DRHIPreference]\r\nPreferredFeatureLevel=sm6\r\n");
    atomicFile(ini, input);
    Config oldFortnite(input);
    const Field fullscreen{"[/Script/FortniteGame.FortGameUserSettings]", "FullscreenMode", "0"};
    oldFortnite.set(fullscreen, fullscreen.value);
    applyChanges(L"fortnite", {change(Kind::file, ini.wstring(), L"fortnite", fileValue(oldFortnite.save()))});
    applyChanges(L"fortnite", gameChanges({L"fortnite", {}, {}, {}, {}}, ini), true);
    check(journalState(L"fortnite") == 1 && !legacyGameJournal(L"fortnite"), L"Личная запись Fortnite не обнаружена.");
    auto current = contents(ini);
    for (const auto literal : {"sg.ResolutionQuality=73\r\n", "PotentiallyUpscaledResolutionQuality=82.000000\r\n",
            "NeverUpscaledResolutionQuality=73.000000\r\n", "ResolutionSizeX=2560\r\n", "PreferredFeatureLevel=es31\r\n",
            "PreferredRHI=dx12\r\n", "sg.ShadowQuality=0\r\n", "sg.TextureQuality=0\r\n",
            "sg.ViewDistanceQuality=0\r\n", "bUseVSync=False\r\n", "DisplayGamma=2.200000\r\n",
            "bUseHDRDisplayOutput=False\r\n", "FullscreenMode=1\r\n"})
        check(current.find(literal) != std::string::npos, L"Профиль Fortnite не прошёл проверку.");
    const auto r = current.find("sg.ResolutionQuality=73");
    current.replace(r, 23, "sg.ResolutionQuality=65");
    atomicFile(ini, bytes(current));
    restore(L"fortnite");
    current = contents(ini);
    check(current.find("sg.ResolutionQuality=65\r\n") != std::string::npos &&
          current.find("bUseVSync=True\r\n") != std::string::npos && current.find("PreferredRHI=") == std::string::npos,
          L"Откат Fortnite не сохранил более новую настройку пользователя.");
    const auto afterRollback = readFile(ini);
    applyChanges(L"fortnite", gameChanges({L"fortnite", {}, {}, {}, {}}, ini, GamePreset::clarity, FortniteRenderer::directX12));
    current = contents(ini);
    for (const auto literal : {"sg.ViewDistanceQuality=2\r\n", "sg.TextureQuality=1\r\n", "sg.ResolutionQuality=65\r\n",
            "PreferredFeatureLevel=sm6\r\n", "PreferredRHI=dx12\r\n", "sg.ShadowQuality=0\r\n"})
        check(current.find(literal) != std::string::npos, L"Пресет FPS + чёткость не прошёл проверку.");
    applyChanges(L"fortnite", gameChanges({L"fortnite", {}, {}, {}, {}}, ini,
        GamePreset::clarity, FortniteRenderer::directX12, 144), true);
    check(contents(ini).find("FrameRateLimit=144.000000\r\n") != std::string::npos, L"Лимит кадров Fortnite не сохранился.");
    applyChanges(L"fortnite", gameChanges({L"fortnite", {}, {}, {}, {}}, ini), true);
    current = contents(ini);
    check(current.find("PreferredFeatureLevel=es31\r\n") != std::string::npos &&
        current.find("sg.ResolutionQuality=65\r\n") != std::string::npos, L"Рендер Fortnite не переключился обратно.");
    restore(L"fortnite");
    check(readFile(ini) == afterRollback, L"Откат пресета Fortnite отличается от сохранённого конфига.");

    const auto csVideo = bytes("\"video.cfg\"\n{\n\t\"VendorID\" \"4318\"\n\t\"setting.defaultres\" \"1920\"\n"
        "\t\"setting.fullscreen\" \"0\"\n\t\"setting.nowindowborder\" \"1\"\n\t\"setting.videocfg_hdr_detail\" \"3\"\n"
        "\t\"setting.r_csgo_fsr_upsample\" \"2\"\n\t\"setting.mat_viewportscale\" \"0.770000\"\n"
        "\t\"setting.msaa_samples\" \"4\"\n\t\"setting.videocfg_dynamic_shadows\" \"1\"\n}\n");
    const auto csMachine = bytes("\"config\"\n{\n\t\"fps_max\" \"400\"\n\t\"fps_max_ui$2\" \"120\"\n"
        "\t\"r_fullscreen_gamma\" \"2.2\"\n\t\"r_player_visibility_mode\" \"0\"\n}\n");
    atomicFile(cs, csVideo);
    atomicFile(convars, csMachine);
    Config oldCs(csVideo);
    for (const auto& field : legacyDisplayFields(L"cs2")) oldCs.set(field, field.value);
    applyChanges(L"cs2", {change(Kind::file, cs.wstring(), L"cs2", fileValue(oldCs.save()))});
    applyChanges(L"cs2", gameChanges({L"cs2", {}, {}, {}, {}}, cs), true);
    check(contents(cs).find("\"setting.msaa_samples\" \"0\"") != std::string::npos &&
        contents(cs).find("\"setting.videocfg_dynamic_shadows\" \"0\"") != std::string::npos &&
        contents(cs).find("\"setting.videocfg_hdr_detail\" \"3\"") != std::string::npos &&
        contents(cs).find("\"setting.fullscreen\" \"0\"") != std::string::npos &&
        contents(cs).find("\"setting.nowindowborder\" \"1\"") != std::string::npos &&
        contents(cs).find("\"setting.r_csgo_fsr_upsample\" \"0\"") != std::string::npos &&
        contents(cs).find("\"setting.mat_viewportscale\" \"1.000000\"") != std::string::npos &&
        contents(cs).find("\"setting.defaultres\" \"1920\"") != std::string::npos &&
        contents(convars).find("\"fps_max\" \"0\"") != std::string::npos &&
        contents(convars).find("\"r_fullscreen_gamma\" \"2.2\"") != std::string::npos &&
        contents(convars).find("\"r_player_visibility_mode\" \"1\"") != std::string::npos &&
        contents(convars).find("\"fps_max_ui$2\" \"120\"") != std::string::npos,
        L"Профиль CS2 не прошёл проверку.");
    applyChanges(L"cs2", gameChanges({L"cs2", {}, {}, {}, {}}, cs, GamePreset::clarity), true);
    check(contents(cs).find("\"setting.msaa_samples\" \"2\"") != std::string::npos &&
        contents(cs).find("\"setting.videocfg_dynamic_shadows\" \"1\"") != std::string::npos &&
        contents(convars).find("\"fps_max\" \"0\"") != std::string::npos, L"Переустановка профиля CS2 не прошла проверку.");
    applyChanges(L"cs2", gameChanges({L"cs2", {}, {}, {}, {}}, cs, GamePreset::clarity, FortniteRenderer::performance, 144), true);
    check(contents(convars).find("\"fps_max\" \"144\"") != std::string::npos, L"Лимит кадров CS2 не сохранился.");
    restore(L"cs2");
    check(readFile(cs) == csVideo && readFile(convars) == csMachine, L"Откат CS2 различается с исходными файлами.");
    atomicFile(cs, oldCs.save());
    applyChanges(L"cs2", gameChanges({L"cs2", {}, {}, {}, {}}, cs));
    check(contents(cs).find("\"setting.videocfg_hdr_detail\" \"-1\"") != std::string::npos,
        L"CS2 не исправил устаревшее значение HDR без резервной копии.");
    restore(L"cs2");
}
}
