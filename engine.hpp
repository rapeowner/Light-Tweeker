#pragma once

#include <windows.h>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fp {

using W = std::wstring;
using Bytes = std::vector<unsigned char>;
namespace fs = std::filesystem;

struct Error { W message; };
[[noreturn]] void fail(W message);
W message(DWORD code);
W lower(W s);
W trim(W s);
W utf8(const std::string& s);
W env(const wchar_t* key);
fs::path home();
bool admin();
DWORD windowsBuild();
W systemExe(const W& name);
void launch(const W& target, const W& arguments = {}, bool elevate = false);
W quote(const W& arg);

struct Command { DWORD code; W output; };
Command run(const W& exe, const W& args, DWORD timeout = 30000);
Command powershell(const W& script, DWORD timeout = 30000);
W checked(Command result);

struct Value {
    DWORD type = 0;
    Bytes bytes;
    bool operator==(const Value&) const = default;
};

enum class Kind : DWORD { user, machine, file, activePower, powerScheme, spi, bcd, nvidia, nvidiaProfile };
struct Change {
    Kind kind;
    W key;
    W name;
    Value before;
    Value after;
    std::optional<Value> previous = {};
};

Value dword(DWORD value);
Value string(const W& value);
DWORD number(const Value& value);
W str(const Value& value);
Value read(Kind kind, const W& key, const W& name = {});
Change change(Kind kind, W key, W name, Value desired);
void write(const Change& c, const Value& value);
void applyChanges(const W& id, const std::vector<Change>& changes, bool replace = false);
Value previousSettingOrCurrent(const W& id, const Change& edit);
std::optional<Change> savedChange(const W& id, const Change& edit);
void restore(const W& id, const fs::path& config = {});
std::vector<W> journals();
bool managed(const W& id);
bool isGameConfigJournal(const W& id);
bool legacyGameJournal(const W& id);
bool validGameChange(const W& id, const Change& change);
int journalState(const W& id, const fs::path& config = {});
bool matches(const std::vector<Change>& changes);
Bytes readFile(const fs::path& path);
void atomicFile(const fs::path& path, const Bytes& bytes);
Value fileValue(Bytes data);
std::optional<Bytes> restoreGameFile(const Change& c, const Bytes& current);
bool gameFieldsMatch(const Change& c, const Bytes& current);
bool running(const std::vector<W>& executables);

struct Item {
    W id, title, description, category;
    bool recommended = false, bulk = false, reboot = false, elevated = false, confirm = false;
    std::function<std::vector<Change>()> prepare;
    std::function<W()> action;
};

std::vector<Item> items();
struct GameConfig {
    W id, title, exe;
    std::vector<fs::path> configs;
    fs::path executable;
    W renderer{};
};
GameConfig game(const W& id);
enum class GamePreset { maximumFps, clarity };
enum class FortniteRenderer { performance, directX12 };
std::vector<Change> gameChanges(const GameConfig& game, const fs::path& path,
    GamePreset preset = GamePreset::maximumFps, FortniteRenderer renderer = FortniteRenderer::performance, unsigned fpsLimit = 0);
W fortniteFlags(FortniteRenderer renderer);
std::vector<Change> gpuPreferences();
Value nvidiaRead(const W& exe, const W& setting);
void nvidiaWrite(const W& exe, const W& setting, const Value& desired);
Value nvidiaProfileRead(const W& exe);
void nvidiaProfileWrite(const W& exe, const Value& desired);
W nvidiaPlan(const GameConfig& game, bool maximum = true);
bool nvidiaAvailable();
W gameName(const W& exe);
void selfTest(const fs::path& directory);
void gameSelfTest(const fs::path& directory);

}
