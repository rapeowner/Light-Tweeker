#include "engine.hpp"
#include <objbase.h>
#include <powrprof.h>
#include <sddl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <fstream>

namespace fp {
namespace {
constexpr size_t maxFile = 32 * 1024 * 1024;
struct Handle {
    HANDLE value;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

fs::path testHome;
Bytes tokenUser(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    Bytes data(size);
    if (!GetTokenInformation(token, TokenUser, data.data(), size, &size)) fail(message(GetLastError()));
    return data;
}
void restrictFileToken(HANDLE source, HANDLE* restricted) {
    auto user = tokenUser(source);
    std::array<unsigned char, SECURITY_MAX_SID_SIZE> adminSid{}, usersSid{}, mediumSid{};
    DWORD size = static_cast<DWORD>(adminSid.size());
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, adminSid.data(), &size))
        fail(message(GetLastError()));
    SID_AND_ATTRIBUTES administrators{adminSid.data(), 0};
    size = static_cast<DWORD>(usersSid.size());
    if (!CreateWellKnownSid(WinBuiltinUsersSid, nullptr, usersSid.data(), &size))
        fail(message(GetLastError()));
    SID_AND_ATTRIBUTES permitted[]{
        {reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, 0},
        {usersSid.data(), 0}
    };
    if (!CreateRestrictedToken(source, DISABLE_MAX_PRIVILEGE | WRITE_RESTRICTED, 1, &administrators,
            0, nullptr, static_cast<DWORD>(std::size(permitted)), permitted, restricted)) fail(message(GetLastError()));
    size = static_cast<DWORD>(mediumSid.size());
    if (!CreateWellKnownSid(WinMediumLabelSid, nullptr, mediumSid.data(), &size)) fail(message(GetLastError()));
    TOKEN_MANDATORY_LABEL medium{{mediumSid.data(), SE_GROUP_INTEGRITY}};
    if (!SetTokenInformation(*restricted, TokenIntegrityLevel, &medium, sizeof medium + GetLengthSid(mediumSid.data())))
        fail(message(GetLastError()));
}
struct FileIdentity {
    Handle identity{nullptr};
    bool impersonating = false;
    FileIdentity() {
        if (!admin()) return;
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT, &token))
            fail(message(GetLastError()));
        Handle current{token};
        TOKEN_ELEVATION_TYPE type{};
        DWORD size = 0;
        if (!GetTokenInformation(token, TokenElevationType, &type, sizeof type, &size)) fail(message(GetLastError()));
        if (type == TokenElevationTypeFull) {
            TOKEN_LINKED_TOKEN result{};
            if (GetTokenInformation(token, TokenLinkedToken, &result, sizeof result, &size)) {
                TOKEN_ELEVATION elevation{};
                if (GetTokenInformation(result.LinkedToken, TokenElevation, &elevation, sizeof elevation, &size)
                        && !elevation.TokenIsElevated)
                    identity.value = result.LinkedToken;
                else CloseHandle(result.LinkedToken);
            }
        }
        if (!identity.value) restrictFileToken(token, &identity.value);
        if (!ImpersonateLoggedOnUser(identity.value)) fail(message(GetLastError()));
        impersonating = true;
    }
    ~FileIdentity() { if (impersonating) RevertToSelf(); }
};

fs::path systemJournal(const W& id) {
    if (id.empty() || id.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-") != W::npos)
        fail(L"Недопустимое имя записи восстановления.");
    return home() / L"restore" / (id + L".fpb");
}
fs::path gameJournalFolder() {
    return !testHome.empty() ? testHome / L"game-restore" :
        fs::path(env(L"LOCALAPPDATA")) / L"FramePilot" / L"game-restore";
}
struct Journal {
    fs::path path;
    bool personal;
};
Journal journal(const W& id) {
    const auto system = systemJournal(id);
    if (!isGameConfigJournal(id) || fs::exists(system)) return {system, false};
    return {gameJournalFolder() / (id + L".fpb"), true};
}
struct GameJournalLock {
    Handle handle{nullptr};
    explicit GameJournalLock(const W& id) {
        if (!isGameConfigJournal(id)) return;
        FileIdentity identity;
        const auto folder = gameJournalFolder();
        fs::create_directories(folder);
        const auto path = folder / (id + L".lock");
        handle.value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle.value == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            fail(error == ERROR_SHARING_VIOLATION ? L"Этот игровой профиль уже обрабатывается." : message(error));
        }
    }
};

W userSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) fail(message(GetLastError()));
    Handle h{token};
    auto buffer = tokenUser(token);
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &sid))
        fail(message(GetLastError()));
    W result(sid);
    LocalFree(sid);
    return result;
}

void prepareJournal() {
    if (!testHome.empty()) return;
    const auto destination = home();
    if (fs::is_directory(destination)) return;
    const W sddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGX;;;OW)(A;OICI;GRGX;;;" + userSid() + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
        fail(message(GetLastError()));
    fs::create_directories(destination.parent_path());
    SECURITY_ATTRIBUTES security{sizeof security, descriptor, FALSE};
    const BOOL ok = CreateDirectoryW(destination.c_str(), &security);
    const DWORD error = GetLastError();
    LocalFree(descriptor);
    if (!ok && error != ERROR_ALREADY_EXISTS) fail(message(error));
}

void verify(DWORD code) {
    if (code != ERROR_SUCCESS) fail(message(code));
}

GUID guid(const W& text) {
    GUID value{};
    if (FAILED(CLSIDFromString(text.c_str(), &value))) fail(L"Некорректный GUID.");
    return value;
}

W guidText(const GUID& value) {
    wchar_t text[40]{};
    StringFromGUID2(value, text, 40);
    return lower(text);
}

Value registry(Kind kind, const W& path, const W& name) {
    DWORD type = 0, length = 0;
    HKEY key = nullptr;
    auto rc = RegOpenKeyExW(kind == Kind::user ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE,
        path.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) return {};
    verify(rc);
    rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &length);
    Value result;
    if (rc == ERROR_SUCCESS && length <= maxFile) {
        result = {type + 1, Bytes(length)};
        rc = RegQueryValueExW(key, name.c_str(), nullptr, &type, result.bytes.data(), &length);
        result.bytes.resize(length <= maxFile ? length : 0);
    } else if (rc == ERROR_SUCCESS) rc = ERROR_FILE_TOO_LARGE;
    RegCloseKey(key);
    if (rc == ERROR_FILE_NOT_FOUND) return {};
    verify(rc);
    return result;
}

void registryWrite(const Change& c, const Value& v) {
    HKEY key = nullptr;
    const auto root = c.kind == Kind::user ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
    const auto access = KEY_SET_VALUE | KEY_WOW64_64KEY;
    auto rc = RegOpenKeyExW(root, c.key.c_str(), 0, access, &key);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) {
        if (!v.type) return;
        rc = RegCreateKeyExW(root, c.key.c_str(), 0, nullptr, 0, access, nullptr, &key, nullptr);
    }
    const W hive = c.kind == Kind::user ? L"HKCU\\" : L"HKLM\\";
    if (rc != ERROR_SUCCESS) fail(L"Не удалось открыть раздел " + hive + c.key + L" для записи. " + message(rc));
    rc = v.type ? RegSetValueExW(key, c.name.c_str(), 0, v.type - 1, v.bytes.data(),
        static_cast<DWORD>(v.bytes.size())) : RegDeleteValueW(key, c.name.c_str());
    RegCloseKey(key);
    if (!v.type && rc == ERROR_FILE_NOT_FOUND) return;
    if (rc != ERROR_SUCCESS) fail(W(v.type ? L"Не удалось записать " : L"Не удалось удалить ") + c.name +
        L" в " + hive + c.key + L". " + message(rc));
}

Value spiRead(const W& name) {
    UINT code = static_cast<UINT>(std::stoul(name));
    if (code == SPI_GETMENUSHOWDELAY) {
        UINT delay = 0;
        if (!SystemParametersInfoW(code, 0, &delay, 0)) fail(message(GetLastError()));
        return dword(delay);
    }
    int mouse[3]{};
    BOOL flag = FALSE;
    ANIMATIONINFO animation{sizeof(ANIMATIONINFO), 0};
    void* data = code == SPI_GETMOUSE ? static_cast<void*>(mouse) :
        code == SPI_GETANIMATION ? static_cast<void*>(&animation) : static_cast<void*>(&flag);
    if (!SystemParametersInfoW(code, code == SPI_GETANIMATION ? sizeof animation : 0, data, 0))
        fail(message(GetLastError()));
    if (code == SPI_GETMOUSE) {
        const auto p = reinterpret_cast<const unsigned char*>(mouse);
        return {REG_BINARY + 1, Bytes(p, p + sizeof mouse)};
    }
    return dword(code == SPI_GETANIMATION ? animation.iMinAnimate != 0 : flag != 0);
}

void spiWrite(const W& name, const Value& value) {
    UINT code = static_cast<UINT>(std::stoul(name));
    constexpr UINT flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    BOOL ok = FALSE;
    if (code == SPI_GETMOUSE && value.bytes.size() == 3 * sizeof(int)) {
        int mouse[3];
        std::memcpy(mouse, value.bytes.data(), sizeof mouse);
        ok = SystemParametersInfoW(SPI_SETMOUSE, 0, mouse, flags);
    } else if (code == SPI_GETANIMATION) {
        ANIMATIONINFO animation{sizeof(ANIMATIONINFO), number(value) ? 1 : 0};
        ok = SystemParametersInfoW(SPI_SETANIMATION, sizeof animation, &animation, flags);
    } else if (code == SPI_GETMENUSHOWDELAY) {
        ok = SystemParametersInfoW(SPI_SETMENUSHOWDELAY, number(value), nullptr, flags);
    } else {
        ok = SystemParametersInfoW(code + 1, 0,
            reinterpret_cast<void*>(static_cast<UINT_PTR>(number(value))), flags);
    }
    if (!ok) fail(message(GetLastError()));
}

void append(Bytes& bytes, const void* value, size_t count) {
    if (!count) return;
    const auto p = static_cast<const unsigned char*>(value);
    bytes.insert(bytes.end(), p, p + count);
}

void integer(Bytes& bytes, DWORD value) { append(bytes, &value, sizeof value); }

void blob(Bytes& bytes, const void* p, size_t size) {
    if (size > maxFile) fail(L"Запись восстановления слишком велика.");
    integer(bytes, static_cast<DWORD>(size));
    append(bytes, p, size);
}

struct Reader {
    Bytes data;
    size_t cursor = 0;
    void copy(void* dest, size_t count) {
        if (count > data.size() - cursor) fail(L"Запись восстановления повреждена.");
        if (count) std::memcpy(dest, data.data() + cursor, count);
        cursor += count;
    }
    DWORD integer() { DWORD value; copy(&value, sizeof value); return value; }
    Bytes blob() {
        DWORD size = integer();
        if (size > data.size() - cursor) fail(L"Запись восстановления повреждена.");
        Bytes result(size);
        copy(result.data(), size);
        return result;
    }
    W string() {
        const auto bytes = blob();
        if (bytes.size() % sizeof(wchar_t)) fail(L"Запись восстановления повреждена.");
        W result(bytes.size() / sizeof(wchar_t), L'\0');
        if (!bytes.empty()) std::memcpy(result.data(), bytes.data(), bytes.size());
        return result;
    }
    Value value() { DWORD type = integer(); return {type, blob()}; }
};

bool validJournalFile(const W& id, const Change& change) {
    if (testHome.empty()) return validGameChange(id, change);
    const fs::path path(change.key);
    return change.kind == Kind::file && change.before.type == 1 && change.after.type == 1 &&
        path.is_absolute() && (path.lexically_normal().parent_path() == testHome ||
            (id == L"cs2" && path.lexically_normal().parent_path() == testHome / L"other-steam-account")) &&
        ((id == L"fortnite" && change.name == id && path.filename() == L"GameUserSettings.ini") ||
         (id == L"cs2" && ((change.name == id && path.filename() == L"cs2_video.txt") ||
                          (change.name == L"cs2-fps" && path.filename() == L"cs2_machine_convars.vcfg"))));
}

void save(const W& id, const Journal& destination, const std::vector<Change>& changes) {
    const bool transitional = std::any_of(changes.begin(), changes.end(), [](const auto& c) { return c.previous.has_value(); });
    Bytes output{'F','P','B', static_cast<unsigned char>(transitional ? '2' : '1')};
    integer(output, static_cast<DWORD>(changes.size()));
    for (const auto& c : changes) {
        integer(output, static_cast<DWORD>(c.kind));
        blob(output, c.key.data(), c.key.size() * sizeof(wchar_t));
        blob(output, c.name.data(), c.name.size() * sizeof(wchar_t));
        integer(output, c.before.type);
        blob(output, c.before.bytes.data(), c.before.bytes.size());
        integer(output, c.after.type);
        blob(output, c.after.bytes.data(), c.after.bytes.size());
        if (transitional) {
            integer(output, c.previous.has_value());
            if (c.previous) {
                integer(output, c.previous->type);
                blob(output, c.previous->bytes.data(), c.previous->bytes.size());
            }
        }
    }
    if (output.size() > maxFile) fail(L"Запись восстановления слишком велика.");
    if (destination.personal) {
        for (const auto& c : changes)
            if (!validJournalFile(id, c)) fail(L"Запись содержит неподдерживаемый файл игры.");
        FileIdentity identity;
        atomicFile(destination.path, output);
    } else {
        prepareJournal();
        atomicFile(destination.path, output);
    }
}

std::vector<Change> load(const W& id, const Journal& source) {
    Reader r{[&] {
        if (source.personal) {
            FileIdentity identity;
            return readFile(source.path);
        }
        return readFile(source.path);
    }()};
    std::array<char, 4> signature{};
    r.copy(signature.data(), signature.size());
    const bool transitional = signature == std::array<char, 4>{'F','P','B','2'};
    if (!transitional && signature != std::array<char, 4>{'F','P','B','1'}) fail(L"Неверный формат записи восстановления.");
    const auto count = r.integer();
    if (count > 1000) fail(L"Запись восстановления повреждена.");
    std::vector<Change> values;
    for (DWORD i = 0; i < count; ++i) {
        auto kind = r.integer();
        if (kind > static_cast<DWORD>(Kind::nvidiaProfile)) fail(L"Неизвестная операция восстановления.");
        values.push_back({static_cast<Kind>(kind), r.string(), r.string(), r.value(), r.value()});
        if (transitional && r.integer()) values.back().previous = r.value();
    }
    if (r.cursor != r.data.size()) fail(L"Запись восстановления повреждена.");
    if (source.personal)
        for (const auto& c : values)
            if (!validJournalFile(id, c) || (c.previous && c.previous->type != 1))
                fail(L"Запись содержит неподдерживаемый файл игры.");
    return values;
}

Value readBcd(const W& name) {
    auto output = checked(run(systemExe(L"bcdedit.exe"), L"/enum {current}"));
    size_t start = 0;
    while (start < output.size()) {
        const auto end = output.find(L'\n', start);
        const auto line = trim(output.substr(start, end == W::npos ? end : end - start));
        const auto space = line.find_first_of(L" \t");
        if (space != W::npos && lower(line.substr(0, space)) == lower(name)) {
            auto value = lower(trim(line.substr(space)));
            if (value == L"yes" || value == L"да" || value == L"true") return string(L"yes");
            if (value == L"no" || value == L"нет" || value == L"false") return string(L"no");
            fail(L"Не распознано значение BCD: " + value);
        }
        if (end == W::npos) break;
        start = end + 1;
    }
    return {};
}

W decode(const Bytes& bytes) {
    if (bytes.empty()) return {};
    if (bytes.size() >= 2 && ((bytes[0] == 255 && bytes[1] == 254) || bytes[1] == 0)) {
        const size_t offset = bytes[1] == 254 ? 2 : 0;
        W result((bytes.size() - offset) / 2, L'\0');
        std::memcpy(result.data(), bytes.data() + offset, result.size() * 2);
        return result;
    }
    const auto input = reinterpret_cast<const char*>(bytes.data());
    const auto len = static_cast<int>(bytes.size());
    const bool isUtf8 = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input, len, nullptr, 0) != 0;
    const UINT cp = isUtf8 ? CP_UTF8 : GetOEMCP();
    W result(MultiByteToWideChar(cp, 0, input, len, nullptr, 0), L'\0');
    MultiByteToWideChar(cp, 0, input, len, result.data(), static_cast<int>(result.size()));
    if (!result.empty() && result.front() == 0xfeff) result.erase(0, 1);
    return result;
}
}

[[noreturn]] void fail(W text) { throw Error{std::move(text)}; }
W message(DWORD code) {
    wchar_t out[768]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, out, 768, nullptr);
    return trim(out) + L" (" + std::to_wstring(code) + L")";
}
W lower(W s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}
W trim(W s) {
    const auto start = s.find_first_not_of(L" \r\t\n");
    if (start == W::npos) return {};
    return s.substr(start, s.find_last_not_of(L" \r\t\n") + 1 - start);
}
W utf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    W result(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), n);
    return result;
}
W env(const wchar_t* key) {
    DWORD n = GetEnvironmentVariableW(key, nullptr, 0);
    if (!n) return {};
    W result(n, L'\0');
    n = GetEnvironmentVariableW(key, result.data(), n);
    result.resize(n);
    return result;
}
fs::path home() {
    if (!testHome.empty()) return testHome;
    static const auto path = fs::path(systemExe(L"FramePilotData")) / userSid();
    return path;
}
bool admin() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    Handle h{token};
    TOKEN_ELEVATION t{};
    DWORD returned{};
    return GetTokenInformation(token, TokenElevation, &t, sizeof t, &returned) && t.TokenIsElevated;
}
DWORD windowsBuild() {
    OSVERSIONINFOW info{sizeof info};
    auto* module = GetModuleHandleW(L"ntdll.dll");
    using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
    const auto proc = reinterpret_cast<Version>(GetProcAddress(module, "RtlGetVersion"));
    return proc && proc(&info) == 0 ? info.dwBuildNumber : 0;
}
W systemExe(const W& name) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    return (fs::path(system) / name).wstring();
}
void launch(const W& target, const W& arguments, bool elevate) {
    SHELLEXECUTEINFOW s{sizeof s};
    s.lpVerb = elevate ? L"runas" : L"open";
    s.lpFile = target.c_str();
    s.lpParameters = arguments.empty() ? nullptr : arguments.c_str();
    s.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&s)) fail(message(GetLastError()));
}
W quote(const W& arg) {
    W result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result += c;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

Command run(const W& exe, const W& args, DWORD timeout) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    Handle reader{nullptr}, writer{nullptr};
    if (!CreatePipe(&reader.value, &writer.value, &sa, 0) ||
        !SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0)) fail(message(GetLastError()));
    Handle input{CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) fail(message(GetLastError()));
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writer.value;
    si.hStdError = writer.value;
    si.hStdInput = input.value;
    PROCESS_INFORMATION pi{};
    W command = quote(exe) + L" " + args;
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        fail(message(GetLastError()));
    Handle process{pi.hProcess}, thread{pi.hThread};
    CloseHandle(writer.value);
    writer.value = nullptr;
    const auto start = GetTickCount64();
    Bytes output;
    std::array<unsigned char, 8192> chunk{};
    bool exited = false;
    while (true) {
        DWORD available = 0;
        if (PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr) && available) {
            DWORD size = 0;
            if (ReadFile(reader.value, chunk.data(), std::min<DWORD>(available, static_cast<DWORD>(chunk.size())), &size, nullptr)) {
                const size_t limit = std::min<size_t>(size, maxFile - output.size());
                output.insert(output.end(), chunk.begin(), chunk.begin() + limit);
            }
        } else if (exited) {
            break;
        }
        if (!exited) {
            const DWORD wait = WaitForSingleObject(process.value, available ? 0 : 25);
            if (wait == WAIT_OBJECT_0) exited = true;
            else if (wait == WAIT_FAILED) fail(message(GetLastError()));
            else if (timeout != INFINITE && GetTickCount64() - start >= timeout) {
                TerminateProcess(process.value, ERROR_TIMEOUT);
                WaitForSingleObject(process.value, 2000);
                fail(L"Превышено время ожидания системной команды.");
            }
        }
    }
    DWORD exit = 0;
    verify(GetExitCodeProcess(process.value, &exit) ? ERROR_SUCCESS : GetLastError());
    return {exit, decode(output)};
}
Command powershell(const W& script, DWORD timeout) {
    W command = L"[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false); $ErrorActionPreference='Stop'; " + script;
    return run(systemExe(L"WindowsPowerShell\\v1.0\\powershell.exe"),
        L"-NoLogo -NoProfile -NonInteractive -Command " + quote(command), timeout);
}
W checked(Command result) {
    if (result.code != 0) fail(result.output.empty() ? message(result.code) : trim(result.output));
    return trim(std::move(result.output));
}

Value dword(DWORD value) {
    Bytes bytes;
    append(bytes, &value, sizeof value);
    return {REG_DWORD + 1, std::move(bytes)};
}
Value string(const W& value) {
    Bytes bytes;
    append(bytes, value.c_str(), (value.size() + 1) * sizeof(wchar_t));
    return {REG_SZ + 1, std::move(bytes)};
}
DWORD number(const Value& value) {
    DWORD result{};
    if (value.type != REG_DWORD + 1 || value.bytes.size() != sizeof result) fail(L"Ожидалось число DWORD.");
    std::memcpy(&result, value.bytes.data(), sizeof result);
    return result;
}
W str(const Value& value) {
    W result(value.bytes.size() / sizeof(wchar_t), L'\0');
    if (!result.empty()) std::memcpy(result.data(), value.bytes.data(), result.size() * sizeof(wchar_t));
    const auto end = result.find(L'\0');
    if (end != W::npos) result.resize(end);
    return result;
}
Bytes readFile(const fs::path& path) {
    const auto size = fs::file_size(path);
    if (size > maxFile) fail(L"Файл слишком велик: " + path.wstring());
    std::ifstream input(path, std::ios::binary);
    Bytes bytes(static_cast<size_t>(size));
    if (!input || !input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
        fail(L"Не удалось прочитать файл: " + path.wstring());
    return bytes;
}
void atomicFile(const fs::path& path, const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    auto tmp = path;
    tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    struct Cleanup { const fs::path& path; ~Cleanup() { DeleteFileW(path.c_str()); } } cleanup{tmp};
    Handle file{CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE) fail(message(GetLastError()));
    DWORD written = 0;
    if (!WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
        || written != bytes.size() || !FlushFileBuffers(file.value)) fail(message(GetLastError()));
    CloseHandle(file.value);
    file.value = nullptr;
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        fail(message(GetLastError()));
}
Value fileValue(Bytes data) { return {1, std::move(data)}; }

Value read(Kind kind, const W& key, const W& name) {
    switch (kind) {
    case Kind::user:
    case Kind::machine: return registry(kind, key, name);
    case Kind::file: {
        FileIdentity identity;
        return fs::exists(key) ? fileValue(readFile(key)) : Value{};
    }
    case Kind::activePower: {
        GUID* value = nullptr;
        verify(PowerGetActiveScheme(nullptr, &value));
        const W result = guidText(*value);
        LocalFree(value);
        return string(result);
    }
    case Kind::powerScheme: {
        const GUID target = guid(key);
        for (DWORD index = 0;; ++index) {
            GUID value{};
            DWORD size = sizeof value;
            const auto code = PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, index,
                reinterpret_cast<BYTE*>(&value), &size);
            if (code == ERROR_NO_MORE_ITEMS) return {};
            verify(code);
            if (IsEqualGUID(value, target)) return dword(1);
        }
    }
    case Kind::spi: return spiRead(name);
    case Kind::bcd: return readBcd(name);
    case Kind::nvidia: return nvidiaRead(key, name);
    case Kind::nvidiaProfile: return nvidiaProfileRead(key);
    }
    fail(L"Неизвестная операция.");
}
Change change(Kind kind, W key, W name, Value desired) {
    Value before = read(kind, key, name);
    return {kind, std::move(key), std::move(name), std::move(before), std::move(desired)};
}
void write(const Change& c, const Value& v) {
    switch (c.kind) {
    case Kind::user:
    case Kind::machine: registryWrite(c, v); break;
    case Kind::file: {
        FileIdentity identity;
        if (v.type) atomicFile(c.key, v.bytes);
        else fs::remove(c.key);
        break;
    }
    case Kind::activePower: {
        GUID value = guid(str(v));
        verify(PowerSetActiveScheme(nullptr, &value));
        break;
    }
    case Kind::powerScheme: {
        GUID value = guid(c.key);
        if (v.type) {
            const auto source = guidText(guid(c.name));
            const auto target = guidText(value);
            checked(run(systemExe(L"powercfg.exe"), L"/duplicatescheme " + source.substr(1, 36) + L" " + target.substr(1, 36)));
        }
        else verify(PowerDeleteScheme(nullptr, &value));
        break;
    }
    case Kind::spi: spiWrite(c.name, v); break;
    case Kind::bcd:
        checked(run(systemExe(L"bcdedit.exe"), v.type ?
            L"/set {current} " + c.name + L" " + str(v) : L"/deletevalue {current} " + c.name));
        break;
    case Kind::nvidia: nvidiaWrite(c.key, c.name, v); break;
    case Kind::nvidiaProfile: nvidiaProfileWrite(c.key, v); break;
    }
}
bool isGameConfigJournal(const W& id) { return id == L"fortnite" || id == L"cs2"; }
bool legacyGameJournal(const W& id) { return isGameConfigJournal(id) && fs::exists(systemJournal(id)); }
bool journalExists(const Journal& entry) {
    if (entry.personal) {
        FileIdentity identity;
        return fs::exists(entry.path);
    }
    return fs::exists(entry.path);
}
bool managed(const W& id) { return journalExists(journal(id)); }
std::vector<W> journals() {
    std::vector<W> result;
    const auto folder = home() / L"restore";
    if (fs::is_directory(folder)) {
        for (const auto& entry : fs::directory_iterator(folder))
            if (entry.is_regular_file() && entry.path().extension() == L".fpb")
                result.push_back(entry.path().stem().wstring());
    }
    for (const auto* id : {L"fortnite", L"cs2"}) {
        try {
            const auto source = journal(id);
            if (source.personal && journalExists(source)) result.emplace_back(id);
        } catch (...) {}
    }
    std::sort(result.begin(), result.end());
    return result;
}
bool matches(const std::vector<Change>& changes) {
    return !changes.empty() && std::all_of(changes.begin(), changes.end(),
        [](const auto& c) { return c.before == c.after; });
}
bool samePath(fs::path first, fs::path second) {
    return lower(first.lexically_normal().make_preferred().wstring()) ==
        lower(second.lexically_normal().make_preferred().wstring());
}
bool targetsConfig(const Change& edit, const fs::path& config) {
    return config.empty() || (edit.kind == Kind::file &&
        samePath(fs::path(edit.key).parent_path(), config.parent_path()));
}
int journalState(const W& id, const fs::path& config) {
    try {
        const auto source = journal(id);
        if (!journalExists(source)) return 0;
        bool found = false;
        for (const auto& c : load(id, source)) {
            if (!targetsConfig(c, config)) continue;
            found = true;
            const auto current = read(c.kind, c.key, c.name);
            if (current != c.after && !(source.personal && current.type == 1 && gameFieldsMatch(c, current.bytes))) return 2;
        }
        return found ? 1 : 0;
    } catch (...) { return 2; }
}
void restoreJournal(const W& id, const Journal& source, const fs::path& config = {}) {
    if (!journalExists(source)) return;
    if (!source.personal && testHome.empty() && !admin())
        fail(L"Для этой записи отката откройте Light Tweeker с правами администратора.");
    auto records = load(id, source);
    if (!config.empty() && std::none_of(records.begin(), records.end(), [&](const auto& c) { return targetsConfig(c, config); }))
        fail(L"Для этой учётной записи Steam нет сохранённой копии.");
    W errors;
    for (auto it = records.rbegin(); it != records.rend(); ++it) {
        if (!targetsConfig(*it, config)) continue;
        try {
            const auto now = read(it->kind, it->key, it->name);
            if (now == it->before) continue;
            if (now != it->after && (!it->previous || now != *it->previous)) {
                if (it->kind == Kind::file && now.type) {
                    const auto patch = restoreGameFile(*it, now.bytes);
                    if (patch) {
                        if (*patch != now.bytes) write(*it, fileValue(*patch));
                        continue;
                    }
                }
                fail(L"Параметр изменился после применения: " + (it->name.empty() ? it->key : it->name));
            }
            write(*it, it->before);
            if (read(it->kind, it->key, it->name) != it->before)
                fail(L"Не удалось проверить восстановление: " + it->name);
        } catch (const Error& e) { errors += e.message + L"\r\n"; }
        catch (const std::exception& e) { errors += utf8(e.what()) + L"\r\n"; }
    }
    if (!errors.empty()) fail(trim(errors));
    std::erase_if(records, [&](const auto& c) { return targetsConfig(c, config); });
    if (!records.empty()) {
        save(id, source, records);
        return;
    }
    if (source.personal) {
        FileIdentity identity;
        fs::remove(source.path);
    } else fs::remove(source.path);
}
void restore(const W& id, const fs::path& config) {
    GameJournalLock lock(id);
    restoreJournal(id, journal(id), config);
}
bool sameTarget(const Change& a, const Change& b) {
    if (a.kind != b.kind || a.name != b.name) return false;
    if (a.kind != Kind::file) return a.key == b.key;
    return samePath(a.key, b.key);
}
std::optional<Change> savedChange(const W& id, const Change& edit) {
    const auto source = journal(id);
    if (journalExists(source))
        for (const auto& saved : load(id, source))
            if (sameTarget(saved, edit)) return saved;
    return std::nullopt;
}
Value previousSettingOrCurrent(const W& id, const Change& edit) {
    if (const auto saved = savedChange(id, edit); saved && saved->after == edit.before) return saved->before;
    return edit.before;
}
void applyChanges(const W& id, const std::vector<Change>& changes, bool replace) {
    GameJournalLock lock(id);
    const auto destination = journal(id);
    const bool existing = journalExists(destination);
    if (existing && !replace) fail(L"Сначала восстановите предыдущие изменения.");
    if (!destination.personal && testHome.empty() && !admin())
        fail(L"Для этой системной настройки нужны права администратора.");
    std::vector<Change> diff;
    for (const auto& c : changes) if (c.before != c.after) diff.push_back(c);
    if (diff.empty()) return;
    const auto old = existing ? load(id, destination) : std::vector<Change>{};
    auto merged = old;
    for (const auto& edit : diff) {
        const auto match = std::find_if(merged.begin(), merged.end(), [&](const auto& saved) { return sameTarget(saved, edit); });
        if (match == merged.end()) merged.push_back(edit);
        else {
            match->previous = edit.before;
            match->after = edit.after;
        }
    }
    save(id, destination, merged);
    try {
        for (const auto& c : diff) {
            if (read(c.kind, c.key, c.name) != c.before) fail(L"Параметр изменился перед записью: " + c.name);
            write(c, c.after);
            if (read(c.kind, c.key, c.name) != c.after) fail(L"Не удалось проверить значение: " + c.name);
        }
    } catch (...) {
        const auto original = std::current_exception();
        try {
            if (!existing) restoreJournal(id, destination);
            else {
                for (auto it = diff.rbegin(); it != diff.rend(); ++it) {
                    const auto current = read(it->kind, it->key, it->name);
                    if (current == it->after) write(*it, it->before);
                    else if (current != it->before) fail(L"Параметр изменился во время записи: " + it->name);
                }
                save(id, destination, old);
            }
        }
        catch (const Error& e) { fail(L"Часть изменений требует восстановления.\r\n" + e.message); }
        std::rethrow_exception(original);
    }
    if (existing) {
        for (auto& record : merged) record.previous.reset();
        save(id, destination, merged);
    }
}
bool running(const std::vector<W>& executables) {
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    if (snapshot.value == INVALID_HANDLE_VALUE) fail(message(GetLastError()));
    PROCESSENTRY32W process{sizeof process};
    if (!Process32FirstW(snapshot.value, &process)) fail(message(GetLastError()));
    do {
        const W name = lower(process.szExeFile);
        if (std::find(executables.begin(), executables.end(), name) != executables.end()) return true;
    } while (Process32NextW(snapshot.value, &process));
    return false;
}

void selfTest(const fs::path& directory) {
    testHome = fs::absolute(directory).lexically_normal();
    const auto target = testHome / L"test-data.bin";
    if (fs::exists(target) || !journals().empty()) fail(L"Для теста нужна свободная рабочая папка.");
    const Bytes original{1, 2, 3}, changed{5, 6, 7}, external{9};
    atomicFile(target, original);
    applyChanges(L"test", {change(Kind::file, target.wstring(), L"", fileValue(changed))});
    if (readFile(target) != changed || journalState(L"test") != 1) fail(L"Запись не прошла проверку.");
    atomicFile(target, external);
    bool conflict = false;
    try { restore(L"test"); }
    catch (const Error&) { conflict = true; }
    if (!conflict || readFile(target) != external || journalState(L"test") != 2)
        fail(L"Конфликт восстановления не распознан.");
    atomicFile(target, changed);
    restore(L"test");
    if (readFile(target) != original || managed(L"test")) fail(L"Восстановление не прошло проверку.");
    if (checked(powershell(L"Write-Output 'FramePilot OK'")) != L"FramePilot OK")
        fail(L"Команда диагностики не прошла проверку.");
    if (!read(Kind::activePower, {}).type) fail(L"Не удалось прочитать активный план питания.");
    gameSelfTest(testHome);
    const std::string result = "File access without a linked UAC token, personal game journals and rollback, both Fortnite DX12 presets, preserved 3D scale, CS2: OK\n";
    atomicFile(testHome / L"passed.txt", Bytes(result.begin(), result.end()));
}
}
