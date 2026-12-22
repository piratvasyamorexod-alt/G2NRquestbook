#include "log_list.hpp"
#include "archolos_text.hpp"
#include "log_recency.hpp"
#include "mouse_win32.hpp"
#include "mouse_direct_input.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <unordered_set>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace GOTHIC_NAMESPACE {
namespace {

using QuestBookMouse::ClientBounds;
using QuestBookMouse::HasFocus;
using QuestBookMouse::WindowRoot;

constexpr unsigned long paper = 0xFFF0DFBB;
constexpr unsigned long bright = 0xFFFFEAC4;
constexpr unsigned long bronze = 0xFFDDB67D;
constexpr unsigned long muted = 0xFFD6C6A5;
constexpr unsigned long lineInk = 0xFF655740;

struct Box {
    int x = 0, y = 0, width = 0, height = 0;
    bool Hit(POINT p) const {
        return p.x >= x && p.x - x < width && p.y >= y && p.y - y < height;
    }
    int Right() const { return x + width; }
    int Bottom() const { return y + height; }
    bool operator==(const Box&) const = default;
};

struct Topic {
    const oCLogTopic* id;
    std::string title;
    QuestBook::Activity activity;
    std::string nativeText;
    int nativeInstance = 0;
    int nativeRow = -1;
};

enum Category { Current, Done, Failed, Notes, Bestiary, Bounties, CategoryCount };
constexpr int ClassicCategoryCount = Bestiary;
using Topics = std::array<std::vector<Topic>, CategoryCount>;

QuestBook::Recency recency;
unsigned restoreDepth = 0;
unsigned gameScriptDepth = 0;
unsigned worldTransitionDepth = 0;

struct ScopedDepth {
    unsigned& depth;
    explicit ScopedDepth(unsigned& counter) : depth(counter) { ++depth; }
    ~ScopedDepth() { --depth; }
    ScopedDepth(const ScopedDepth&) = delete;
    ScopedDepth& operator=(const ScopedDepth&) = delete;
};

std::optional<Category> GetCategory(const oCLogTopic& topic) {
    if (topic.m_enuSection == oCLogTopic::zELogSection_Notes) return Notes;
    if (topic.m_enuSection != oCLogTopic::zELogSection_Missions) return std::nullopt;
    switch (topic.m_enuStatus) {
    case oCLogTopic::zELogTopicStatus_Running: return Current;
    case oCLogTopic::zELogTopicStatus_Success: return Done;
    case oCLogTopic::zELogTopicStatus_Failure: return Failed;
    default: return std::nullopt;
    }
}

Topics ReadTopics() {
    Topics topics;
    const auto& list = oCLogManager::GetLogManager().m_lstTopics;
    for (auto* node = list.GetNextInList(); node; node = node->GetNextInList()) {
        const auto* topic = node->GetData();
        if (!topic) continue;
        if (const auto tab = GetCategory(*topic)) {
            topics[*tab].push_back({topic, topic->m_strDescription.ToChar(), recency.Get(topic)});
        }
    }
    for (auto& tab : topics) QuestBook::MostRecentFirst(tab);
    return topics;
}

std::optional<POINT> ScreenPoint(const RECT& client, std::optional<POINT> point) {
    if (!point || !screen || !PtInRect(&client, *point)
        || screen->psizex <= 0 || screen->psizey <= 0) return {};
    return POINT{
        (std::min)(screen->psizex - 1, MulDiv(point->x - client.left, screen->psizex, client.right - client.left)),
        (std::min)(screen->psizey - 1, MulDiv(point->y - client.top, screen->psizey, client.bottom - client.top))
    };
}

zCMenuItem* FindMenuItem(zCMenu& menu, const char* id) {
    for (int i = 0; i < menu.m_listItems.GetNumInList(); ++i) {
        auto* item = menu.m_listItems[i];
        if (item && !std::strcmp(item->GetName().ToChar(), id)) return item;
    }
    return nullptr;
}

std::string MenuText(zCMenu& menu, const char* id) {
    if (auto* item = FindMenuItem(menu, id)) return item->GetText(0).ToChar();
    return {};
}

std::string Russian(const wchar_t* text) {
    const int size = WideCharToMultiByte(1251, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string bytes(size, '\0');
    WideCharToMultiByte(1251, 0, text, -1, bytes.data(), size, nullptr, nullptr);
    bytes.pop_back();
    return bytes;
}

struct NativeSection {
    QuestBook::NativeKind kind;
    const char* selector;
    const char* temporaryArray;
    const char* persistentArray;
    const char* entryClass;
    const char* list;
    const char* unlock;
    const char* selected;
    const char* update;
    const char* title;
    const char* details;
    const char* image;
    const char* back;
};

constexpr NativeSection bestiarySection{
    QuestBook::NativeKind::Bestiary, "MENU_ITEM_SEL_BESTIARY", "BESTIARYENTRIES_ARRAY_TMP", "BESTIARYENTRIES_ARRAY", "BESTIARYENTRY",
    "MENU_ITEM_LIST_BESTIARY", "BESTIARYUNLOCKED", "BESTIARY_SELECTEDITEMID",
    "BESTIARY_UPDATESELECTEDITEM", "MENU_ITEM_BESTIARY_CONTENT_VIEWER_TITLE",
    "MENU_ITEM_BESTIARY_CONTENT_VIEWER_DETAILS", "MENU_ITEM_BESTIARY_CONTENT_VIEWER_IMAGE",
    "MENU_ITEM_BESTIARY_CONTENT_VIEWER_BACK"
};
constexpr NativeSection bountySection{
    QuestBook::NativeKind::Bounty, "MENU_ITEM_SEL_BOUNTYLOG", "BOUNTYLOGENTRIES_ARRAY_TMP", "BOUNTYLOGENTRIES_ARRAY", "BOUNTYLOGENTRY",
    "MENU_ITEM_LIST_BOUNTYLOG", "BOUNTYLOGUNLOCKED", "BOUNTYLOG_SELECTEDITEMID",
    "BOUNTYLOG_UPDATESELECTEDITEM", "MENU_ITEM_BOUNTYLOG_CONTENT_VIEWER_TITLE",
    "MENU_ITEM_BOUNTYLOG_CONTENT_VIEWER_DETAILS", "MENU_ITEM_BOUNTYLOG_CONTENT_VIEWER_IMAGE",
    "MENU_ITEM_BOUNTYLOG_CONTENT_VIEWER_BACK"
};

const NativeSection& SectionFor(int tab) { return tab == Bestiary ? bestiarySection : bountySection; }

zCMenuItemList* FindNativeList(zCMenu& menu, const NativeSection& section) {
    auto* item = FindMenuItem(menu, section.list);
    if (!item || item->GetType() != MENU_ITEM_LISTBOX) return nullptr;
    return static_cast<zCMenuItemList*>(item);
}

zCPar_Symbol* FindInteger(const char* name) {
    auto* symbol = parser ? parser->GetSymbol(zSTRING(name)) : nullptr;
    return symbol && symbol->type == zPAR_TYPE_INT && symbol->ele == 1
        && !(symbol->flags & (zPAR_FLAG_CLASSVAR | zPAR_FLAG_EXTERNAL)) ? symbol : nullptr;
}

std::optional<int> ScriptInteger(const char* name) {
    auto* symbol = FindInteger(name);
    if (!symbol) return {};
    int value = 0;
    symbol->GetValue(value, 0);
    return value;
}

int FindScriptFunction(const char* name, unsigned returnType, std::initializer_list<unsigned> parameters) {
    if (!parser || !parser->compiled || !parser->stack.stack) return -1;
    const int index = parser->GetIndex(zSTRING(name));
    const auto* symbol = index < 0 ? nullptr : parser->GetSymbol(index);
    if (!symbol || symbol->type != zPAR_TYPE_FUNC || symbol->ele != parameters.size()
        || (symbol->flags & zPAR_FLAG_EXTERNAL) || !(symbol->flags & zPAR_FLAG_CONST)
        || ((symbol->flags & zPAR_FLAG_RETURN) ? static_cast<unsigned>(symbol->offset) : zPAR_TYPE_VOID) != returnType) {
        return -1;
    }
    int parameterIndex = index + 1;
    for (const auto type : parameters) {
        const auto* parameter = parser->GetSymbol(parameterIndex++);
        if (!parameter || parameter->type != type || parameter->ele != 1
            || (parameter->flags & zPAR_FLAG_CLASSVAR)) return -1;
    }
    return index;
}

struct NativeEvents {
    struct Callback {
        int address = -1;
        zCPar_Symbol* instance = nullptr;
    };
    const zCParser* owner = nullptr;
    const unsigned char* code = nullptr;
    int codeSize = 0;
    Callback bestiary, bountyBegin, bountyReady;

    void Resolve(zCParser& p) {
        if (owner == &p && code == p.stack.stack && codeSize == p.stack.stacksize) return;
        owner = &p;
        code = p.stack.stack;
        codeSize = p.stack.stacksize;
        const auto callback = [&](const char* name, std::initializer_list<unsigned> parameters,
                                  const char* instance) {
            Callback match;
            const auto idx = FindScriptFunction(name, zPAR_TYPE_VOID, parameters);
            if (idx < 0) return match;
            auto* argument = FindInteger(instance);
            if (!argument || parser->GetSymbol(idx + static_cast<int>(parameters.size())) != argument) return match;
            int address = -1;
            parser->GetSymbol(idx)->GetStackPos(address, 0);
            // Confirm the current script stores its final argument in this local at entry.
            // PUSHV <symbol-index>, MOVI. Never guess a fixed VM offset.
            if (address < 0 || address >= codeSize - 5 || code[address] != 65 || code[address + 5] != 9) return match;
            int operand = -1;
            std::memcpy(&operand, code + address + 1, sizeof operand);
            if (operand != idx + static_cast<int>(parameters.size())) return match;
            return Callback{address, argument};
        };
        bestiary = callback("BESTIARY_LOGENTRY", {zPAR_TYPE_STRING, zPAR_TYPE_INT}, "BESTIARY_LOGENTRY.ENTRYINST");
        bountyBegin = callback("BOUNTY_BEGIN", {zPAR_TYPE_STRING, zPAR_TYPE_INT}, "BOUNTY_BEGIN.ENTRYINST");
        bountyReady = callback("BOUNTY_READY", {zPAR_TYPE_INT}, "BOUNTY_READY.ENTRYINST");
    }

    bool Supports(const NativeSection& section) const {
        return section.kind == QuestBook::NativeKind::Bestiary
            ? bestiary.instance != nullptr : bountyBegin.instance && bountyReady.instance;
    }
};
NativeEvents nativeEvents;

bool IsNativeInstance(int index, const NativeSection& section) {
    const auto* instance = index > 0 ? parser->GetSymbol(index) : nullptr;
    if (!instance || instance->type != zPAR_TYPE_INSTANCE) return false;
    const auto* clazz = parser->GetSymbol(zSTRING(section.entryClass));
    if (!clazz || clazz->type != zPAR_TYPE_CLASS) return false;
    for (auto* parent = instance->parent; parent; parent = parent->parent) {
        if (parent == clazz) return true;
        if (parent->type != zPAR_TYPE_PROTOTYPE) break;
    }
    return false;
}

enum class MenuSchema { Classic, NativeCards, UnrecognizedNative };

bool NativeObserverAvailable();

MenuSchema DetectSchema(zCMenu& menu) {
    const bool nativeItems = FindMenuItem(menu, bestiarySection.selector)
        || FindMenuItem(menu, bountySection.selector)
        || FindMenuItem(menu, bestiarySection.list) || FindMenuItem(menu, bountySection.list);
    if (!nativeItems) return MenuSchema::Classic;
    // Do not replace a modded journal we cannot represent. In particular,
    // a bare reference to a Bestiary or Bounty menu item is not a capability.
    if (!NativeObserverAvailable() || !parser || !parser->compiled || gameScriptDepth != 0
        || !FindInteger("BOUNTYLOGCOMPLETEDCOUNT")
        || FindScriptFunction("GETPTR", zPAR_TYPE_INT, {zPAR_TYPE_INT}) < 0
        || FindScriptFunction("GETINST", zPAR_TYPE_INT, {zPAR_TYPE_INT}) < 0) {
        return MenuSchema::UnrecognizedNative;
    }
    nativeEvents.Resolve(*parser);
    const auto textItem = [&](const char* id) {
        auto* item = FindMenuItem(menu, id);
        return item && item->GetType() == MENU_ITEM_TEXT;
    };
    for (const auto* section : {&bestiarySection, &bountySection}) {
        if (!FindMenuItem(menu, section->selector) || !FindNativeList(menu, *section)
            || !FindInteger(section->unlock) || !FindInteger(section->selected)
            || !FindInteger(section->temporaryArray) || !nativeEvents.Supports(*section)
            || !textItem(section->title) || !textItem(section->details)
            || !FindMenuItem(menu, section->image)
            || !FindMenuItem(menu, section->back)
            || FindScriptFunction(section->update, zPAR_TYPE_VOID, {}) < 0) return MenuSchema::UnrecognizedNative;
    }
    return MenuSchema::NativeCards;
}

// The native viewer indexes a temporary LeGo zCArray<int> (handles, not
// identity). Use public script getters for both addresses and instance IDs.
std::optional<int> ScriptCallInt(int function, int argument) {
    if (!parser || function < 0 || gameScriptDepth != 0) return {};
    const auto* result = static_cast<const int*>(parser->CallFunc(function, argument));
    return result ? std::optional<int>(*result) : std::nullopt;
}

bool ReadableRange(const void* ptr, std::size_t count) {
    if (!ptr || !count) return false;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(ptr, &memory, sizeof memory) || memory.State != MEM_COMMIT
        || (memory.Protect & PAGE_GUARD)) return false;
    switch (memory.Protect & 0xFF) {
    case PAGE_READONLY: case PAGE_READWRITE: case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ: case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY: break;
    default: return false;
    }
    const auto offset = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(memory.BaseAddress);
    return offset < memory.RegionSize && count <= memory.RegionSize - offset;
}

struct PreserveScriptInstance {
    zCPar_Symbol* symbol = zCPar_Symbol::instance_sym;
    void* address = zCPar_Symbol::instance_adr;
    int caller = parser->curfuncnr;
    ~PreserveScriptInstance() {
        zCPar_Symbol::instance_sym = symbol;
        zCPar_Symbol::instance_adr = address;
        parser->curfuncnr = caller;
    }
};

const zCArray<int>* ScriptArray(int getPtr, const char* name) {
    const auto handle = ScriptInteger(name);
    if (!handle || *handle <= 0) return nullptr;
    const auto address = ScriptCallInt(getPtr, *handle).value_or(0);
    const auto* array = reinterpret_cast<const zCArray<int>*>(
        static_cast<std::uintptr_t>(static_cast<unsigned int>(address)));
    if (!ReadableRange(array, sizeof *array) || array->numInArray < 0 || array->numInArray > 4096 ||
        array->numInArray > array->numAlloc ||
        (array->numInArray && !ReadableRange(array->parray, sizeof(int) * array->numInArray))) return nullptr;
    return array;
}

std::optional<int> BoundBountyFlag(int instance, const char* field) {
    // All supported native bounty initializers bind READYPTR/FINISHEDPTR
    // using: PUSHV <integer global>; BL _@; PUSHV <class field>; MOVI.
    // Read the binding rather than creating a game instance or assuming names
    // like BOUNTY_<title>_SPAWNINARCHOLOS. Unrecognized code stays unguessed.
    const int addressOf = FindScriptFunction("_@", zPAR_TYPE_INT, {zPAR_TYPE_INT});
    const int fieldIndex = parser->GetIndex(zSTRING(field));
    auto* entry = parser->GetSymbol(instance);
    auto* member = fieldIndex >= 0 ? parser->GetSymbol(fieldIndex) : nullptr;
    if (addressOf < 0 || !entry || !member || member->type != zPAR_TYPE_INT
        || member->ele != 1 || !(member->flags & zPAR_FLAG_CLASSVAR)) return {};
    int binding = -1, pc = -1;
    parser->GetSymbol(addressOf)->GetStackPos(binding, 0);
    entry->GetStackPos(pc, 0);
    const auto* code = parser->stack.stack;
    const int size = parser->stack.stacksize;
    if (binding < 0 || binding >= size || pc < 0 || pc >= size) return {};
    const int end = pc + (std::min)(512, size - pc);
    const auto operand = [&](int address) {
        int value = -1;
        std::memcpy(&value, code + address + 1, sizeof value);
        return value;
    };
    for (; pc < end;) {
        const auto opcode = code[pc];
        if (opcode == 60) break; // RSR
        if (opcode == 65 && end - pc >= 16
            && code[pc + 5] == 61 && operand(pc + 5) == binding
            && code[pc + 10] == 65 && operand(pc + 10) == fieldIndex && code[pc + 15] == 9) {
            const int index = operand(pc);
            auto* global = index >= 0 ? parser->GetSymbol(index) : nullptr;
            if (!global || global->type != zPAR_TYPE_INT || global->ele != 1 ||
                (global->flags & (zPAR_FLAG_CLASSVAR | zPAR_FLAG_EXTERNAL))) return {};
            int value = 0;
            global->GetValue(value, 0);
            return value;
        }
        // Native constructors are straight-line PCode. Avoid guessing how
        // to traverse control flow or added engine instructions.
        switch (opcode) {
        case 61: case 62: case 64: case 65: case 67: case 80: pc += 5; break;
        case 245: pc += 6; break;
        case 9: case 30: case 31: case 32: case 33: case 70: case 71:
        case 72: case 73: case 74: ++pc; break;
        default: return {};
        }
    }
    return {};
}

void PrimeRestoredNative() {
    if (!NativeObserverAvailable() || !parser || !parser->compiled || gameScriptDepth != 0) return;
    const int getPtr = FindScriptFunction("GETPTR", zPAR_TYPE_INT, {zPAR_TYPE_INT});
    if (getPtr < 0) return;
    nativeEvents.Resolve(*parser);
    PreserveScriptInstance context;
    for (const auto* section : {&bestiarySection, &bountySection}) {
        if (!nativeEvents.Supports(*section)) continue;
        const auto* array = ScriptArray(getPtr, section->persistentArray);
        if (!array) continue;
        for (int i = 0; i < array->numInArray; ++i) {
            const int id = array->parray[i]; // persistent array contains instance IDs
            if (!IsNativeInstance(id, *section)) continue;
            auto revision = QuestBook::NativeRevision::Discovered;
            if (section->kind == QuestBook::NativeKind::Bounty
                && (BoundBountyFlag(id, "BOUNTYLOGENTRY.READYPTR") == 3
                    || BoundBountyFlag(id, "BOUNTYLOGENTRY.FINISHEDPTR") == 2)) {
                revision = QuestBook::NativeRevision::Ready;
            }
            recency.PrimeNative(section->kind, id, revision);
        }
    }
}

std::string ViewerTexture(zCMenu& menu, const char* id) {
    auto* item = FindMenuItem(menu, id);
    if (!item || !item->backTex) return {};
    return item->backTex->GetObjectName().ToChar();
}

bool HasCyrillicCaption(zCMenu& menu) {
    const auto caption = MenuText(menu, "MENU_ITEM_SEL_MISSIONS_ACT");
    return std::count_if(caption.begin(), caption.end(), [](unsigned char c) { return c >= 0xC0; }) >= 4;
}

void InitSprite(zCView& view, const char* texture, int alpha = 255) {
    view.InsertBack(zSTRING(texture));
    view.SetAlphaBlendFunc(zRND_ALPHA_FUNC_BLEND);
    view.SetTransparency(alpha);
}

void Place(zCView& view, Box box) {
    view.pposx = box.x;
    view.pposy = box.y;
    view.psizex = box.width;
    view.psizey = box.height;
}

zCOLOR Ink(unsigned long rgba) {
    zCOLOR color;
    color.dword = rgba;
    return color;
}

class JournalPanel : public zCView {
    zCView solid{0, 0, 8, 8}, pointer{0, 0, 8, 8};
    Topics topics;
    std::vector<std::string> entryLines;
    std::vector<std::pair<Box, unsigned long>> marks;
    std::array<Box, CategoryCount> tabs;
    Box bounds, close, list, reading, listTrack, textTrack, cardRect;
    std::array<bool, CategoryCount> available{};
    std::unique_ptr<zCView> cardImage, cardBack;
    std::string nativeTitle, nativeDetails;
    bool cardPending = false;
    int completedBounties = 0;

    int TabCount() const { return archolos ? CategoryCount : ClassicCategoryCount; }
    bool NativeTab() const { return archolos && tab >= ClassicCategoryCount; }

    bool ReadNativeTopics(zCMenu& menu) {
        const int getPtr = FindScriptFunction("GETPTR", zPAR_TYPE_INT, {zPAR_TYPE_INT});
        const int getInst = FindScriptFunction("GETINST", zPAR_TYPE_INT, {zPAR_TYPE_INT});
        completedBounties = ScriptInteger("BOUNTYLOGCOMPLETEDCOUNT").value_or(-1);
        if (getPtr < 0 || getInst < 0 || completedBounties < 0) return false;
        // GetPtr/GetInst only query the LeGo handle tables. Keep script instance
        // context intact after crossing the engine's CallFunc boundary.
        PreserveScriptInstance scriptContext;
        for (int i = ClassicCategoryCount; i < CategoryCount; ++i) {
            const auto& section = SectionFor(i);
            auto* source = FindNativeList(menu, section);
            const auto unlocked = ScriptInteger(section.unlock);
            if (!source || !unlocked) return false;
            available[i] = *unlocked != 0;
            if (!available[i]) continue;
            const auto& items = source->m_list;
            const int count = items.GetNumInList();
            const int completed = i == Bounties ? completedBounties : 0;
            if (!count && !completed) continue;
            const auto* array = ScriptArray(getPtr, section.temporaryArray);
            if (!array || count < 0 || completed > array->numInArray
                || count != array->numInArray - completed) return false;
            if (!count) continue;
            std::unordered_set<int> seen;
            for (int row = 0; row < count; ++row) {
                const auto index = QuestBook::NativeArrayIndex(row, count, array->numInArray, completed);
                if (!index) return false;
                const int id = ScriptCallInt(getInst, array->parray[*index]).value_or(0);
                if (!IsNativeInstance(id, section)) return false;
                if (!seen.insert(id).second) continue;
                auto known = QuestBook::NativeRevision::Discovered;
                if (section.kind == QuestBook::NativeKind::Bounty &&
                    BoundBountyFlag(id, "BOUNTYLOGENTRY.READYPTR") == 3) known = QuestBook::NativeRevision::Ready;
                recency.PrimeNative(section.kind, id, known);
                topics[i].push_back({nullptr, items[row].title.ToChar(), recency.GetNative(section.kind, id),
                    QuestBook::DecodeNativeLines(items[row].content.ToChar()), id, row});
            }
        }
        return true;
    }

    void QueueCard() {
        nativeTitle.clear();
        nativeDetails.clear();
        cardImage.reset();
        cardBack.reset();
        cardPending = NativeTab() && !topics[tab].empty();
    }

    static std::unique_ptr<zCView> CardTexture(const std::string& texture) {
        if (texture.empty()) return {};
        auto view = std::make_unique<zCView>(0, 0, 8, 8);
        InitSprite(*view, texture.c_str());
        if (!view->backTex) return {};
        return view;
    }
    int tab = Current, selected = 0, listTop = 0, textTop = 0;
    int listRows = 0, textRows = 0, line = 0, inset = 0;
    bool cyrillic = false, dirty = true, closeHovered = false, archolos = false;
    std::string calendar;

    std::string Label(const wchar_t* ru, const char* en) const {
        return cyrillic ? Russian(ru) : en;
    }

    void Normalize(std::string& text) const {
        if (!cyrillic) return;
        std::replace(text.begin(), text.end(), '\xA8', '\xC5');
        std::replace(text.begin(), text.end(), '\xB8', '\xE5');
    }

    int Width(const std::string& text) {
        return GetFont()->GetFontX(zSTRING(text.c_str()));
    }

    void Text(int x, int y, std::string text, int width, unsigned long ink = paper) {
        if (text.empty() || width <= 0) return;
        Normalize(text);
        if (Width(text) > width) {
            const int dots = Width("...");
            if (dots > width) return;
            while (!text.empty() && Width(text) + dots > width) text.pop_back();
            text += "...";
        }
        const zSTRING str(text.c_str());
        auto color = Ink(ink);
        auto shadow = Ink(0xFF0A0907);
        CreateText(anx(x - bounds.x), any(y - bounds.y), str, 0.0f, color, FALSE, TRUE);
        CreateText(anx(x + 1 - bounds.x), any(y + 1 - bounds.y), str, 0.0f, shadow, FALSE, TRUE);
    }

    void WrapLine(std::string_view source, int width, std::vector<std::string>& destination) {
        if (source.empty()) {
            destination.emplace_back();
            return;
        }
        while (!source.empty()) {
            std::size_t length = source.size();
            if (Width(std::string(source)) > width) {
                // Fit a prefix by measured width, including words wider than the pane.
                std::size_t low = 1, high = length;
                while (low < high) {
                    const auto middle = low + (high - low + 1) / 2;
                    if (Width(std::string(source.substr(0, middle))) <= width) low = middle;
                    else high = middle - 1;
                }
                length = low;
                const auto space = source.substr(0, length + 1).find_last_of(" \t");
                if (space != std::string_view::npos && space > 0) length = space;
            }
            destination.emplace_back(source.substr(0, length));
            source.remove_prefix(length);
            const auto start = source.find_first_not_of(" \t");
            if (start == std::string_view::npos) break;
            source.remove_prefix(start);
        }
    }

    std::vector<std::string> Wrap(std::string text, int width) {
        Normalize(text);
        std::vector<std::string> result;
        for (std::size_t begin = 0; begin < text.size();) {
            auto end = text.find('\n', begin);
            if (end == std::string::npos) end = text.size();
            auto paragraph = std::string_view(text).substr(begin, end - begin);
            if (!paragraph.empty() && paragraph.back() == '\r') paragraph.remove_suffix(1);
            WrapLine(paragraph, width, result);
            begin = end + 1;
        }
        return result;
    }

    void AddRule(Box rect, unsigned long ink = lineInk) {
        marks.emplace_back(rect, ink);
    }

    void SpanBar(Box bar, int count, int rows, int offset) {
        if (count <= rows || rows <= 0) return;
        const int thumb = std::clamp(bar.height * rows / count, (std::min)(12, bar.height), bar.height);
        const int y = bar.y + (bar.height - thumb) * offset / (count - rows);
        AddRule({bar.x + bar.width / 2, bar.y, 1, bar.height});
        AddRule({bar.x + bar.width / 2 - 1, y, 3, thumb}, bronze);
    }

    void ReflowText() {
        entryLines.clear();
        const auto& items = topics[tab];
        if (items.empty()) return;
        if (NativeTab()) {
            if (!nativeDetails.empty()) entryLines = Wrap(nativeDetails, reading.width);
            auto description = Wrap(items[selected].nativeText, reading.width);
            if (!entryLines.empty() && !description.empty()) entryLines.emplace_back();
            entryLines.insert(entryLines.end(), std::make_move_iterator(description.begin()),
                              std::make_move_iterator(description.end()));
            return;
        }
        const auto& log = items[selected].id->m_lstEntries;
        for (auto* node = log.GetNextInList(); node; node = node->GetNextInList()) {
            const auto* entry = node->GetData();
            if (!entry) continue;
            auto wrapped = Wrap(entry->m_strDescription.ToChar(), (std::max)(1, reading.width - 12));
            if (wrapped.empty()) continue;
            if (!entryLines.empty()) entryLines.emplace_back();
            entryLines.insert(entryLines.end(), std::make_move_iterator(wrapped.begin()),
                             std::make_move_iterator(wrapped.end()));
        }
    }

    void PaintHeader() {
        const int x = bounds.x + inset;
        const int y = bounds.y + inset / 2;
        const int right = bounds.Right() - inset;
        const int closeWidth = line + 8;
        close = {right - closeWidth, y, closeWidth, line};
        const auto title = Label(L"ЖУРНАЛ ЗАДАНИЙ", "QUEST JOURNAL");
        Text(x, y, title, close.x - x, bronze);
        const int available = close.x - x - Width(title) - 18;
        if (!calendar.empty() && Width(calendar) <= available) {
            Text(close.x - Width(calendar) - 12, y, calendar, available, muted);
        }

        const std::array<std::string, CategoryCount> titles{
            Label(L"Текущие", "Active"), Label(L"Завершенные", "Completed"),
            Label(L"Проваленные", "Failed"), Label(L"Заметки", "Notes"),
            Label(L"Бестиарий", "Bestiary"), Label(L"Розыск", "Bounties")
        };
        const int tabY = y + line + 4;
        AddRule({x, tabY + line - 1, right - x, 1});
        for (int i = 0; i < TabCount(); ++i) {
            const int tabLeft = x + (right - x) * i / TabCount();
            const int tabRight = x + (right - x) * (i + 1) / TabCount();
            tabs[i] = {tabLeft, tabY, tabRight - tabLeft, line};
            auto label = titles[i];
            const auto unread = std::count_if(topics[i].begin(), topics[i].end(),
                [](const Topic& topic) { return topic.activity.unread; });
            if (unread) {
                const auto withCount = label + "  " + std::to_string(unread);
                if (Width(withCount) < tabs[i].width - 8) label = withCount;
            }
            const int pad = (std::max)(4, (tabs[i].width - Width(label)) / 2);
            Text(tabLeft + pad, tabY, label, tabs[i].width - pad - 4,
                 i == tab ? bright : this->available[i] ? bronze : muted);
            if (i == tab) AddRule({tabLeft + 5, tabY + line - 2, tabs[i].width - 10, 2}, bronze);
        }
    }

    void Paint() {
        marks.clear();
        ClrPrintwin();
        PaintHeader();
        const int startY = tabs[0].Bottom() + inset / 2;
        const int footer = bounds.Bottom() - inset / 2 - line;
        const int x = bounds.x + inset, right = bounds.Right() - inset;
        const int split = bounds.x + bounds.width * 43 / 100;
        const auto& items = topics[tab];
        const int count = static_cast<int>(items.size());

        AddRule({split, startY, 1, footer - startY - 6});
        AddRule({x, footer - 5, right - x, 1});
        Text(x, footer, Label(L"Стрелки — выбор   PgUp/PgDn — текст", "Arrows: select   PgUp/PgDn: read"),
             right - x, muted);
        cardRect = {};
        const int listRight = split - 9;
        auto countLabel = Label(L"Записи", "Entries") + "  " + std::to_string(count);
        if (tab == Bounties && available[tab]) {
            countLabel += Label(L"   Выполнено: ", "   Completed: ") + std::to_string(completedBounties);
        }
        Text(x, startY, countLabel, listRight - x, bronze);
        list = {x, startY + line, listRight - x, footer - startY - line - 7};
        listRows = (std::max)(0, list.height / line);
        listTrack = {list.Right() - 9, list.y, 9, listRows * line};
        const int bodyX = split + inset * 2 / 3;
        reading = {bodyX, startY, right - bodyX, footer - startY - 7};
        textRows = 0;
        textTrack = {};
        if (items.empty()) {
            Text(x, list.y, available[tab] ? Label(L"В разделе пока нет записей", "No entries in this section")
                                            : Label(L"Раздел ещё не открыт", "Section not unlocked yet"), list.width, muted);
            return;
        }
        listTop = std::clamp(listTop, 0, (std::max)(0, count - listRows));
        SpanBar(listTrack, count, listRows, listTop);
        for (int i = listTop; i < count && i < listTop + listRows; ++i) {
            const int y = list.y + (i - listTop) * line;
            if (i == selected) AddRule({x - 8, y + 2, 2, line - 5}, bronze);
            if (items[i].activity.unread) AddRule({list.Right() - 20, y + line / 2 - 1, 4, 4}, bronze);
            Text(x, y, items[i].title, list.width - 28, i == selected ? bright : paper);
        }

        const auto heading = Wrap(nativeTitle.empty() ? items[selected].title : nativeTitle, reading.width);
        const int maxTitle = (std::min)(3, (std::max)(1, reading.height / line - 1));
        int y = startY;
        for (std::size_t i = 0; i < heading.size() && i < static_cast<std::size_t>(maxTitle); ++i) {
            Text(bodyX, y, heading[i], reading.width, bright);
            y += line;
        }
        AddRule({bodyX, y, reading.width, 1});
        y += 6;
        if (NativeTab() && (cardImage || cardBack)) {
            const int remaining = reading.Bottom() - y;
            const int cardHeight = (std::min)(remaining / 3, 5 * line);
            if (cardHeight >= line) {
                const int cardWidth = (std::min)(reading.width, cardHeight * (tab == Bounties ? 4 : 2) / 2);
                cardRect = {reading.x + (reading.width - cardWidth) / 2, y, cardWidth, cardHeight};
                y += cardHeight + 5;
            }
        }
        textRows = (std::max)(0, (reading.Bottom() - y) / line);
        const int entries = static_cast<int>(entryLines.size());
        textTop = std::clamp(textTop, 0, (std::max)(0, entries - textRows));
        textTrack = {reading.Right() - 9, y, 9, textRows * line};
        SpanBar(textTrack, entries, textRows, textTop);
        if (!entries && textRows > 0) {
            Text(bodyX, y, Label(L"Текст записи пока пуст", "No text yet"), reading.width, muted);
        }
        for (int i = textTop; i < entries && i < textTop + textRows; ++i) {
            Text(bodyX, y, entryLines[i], reading.width - 12);
            y += line;
        }
    }

    void SelectTopic(int next, bool acknowledge) {
        auto& items = topics[tab];
        if (items.empty()) return;
        next = std::clamp(next, 0, static_cast<int>(items.size()) - 1);
        if (next != selected) {
            selected = next;
            textTop = 0;
            QueueCard();
            ReflowText();
        }
        if (acknowledge && items[selected].activity.unread) {
            if (NativeTab()) recency.ReadNative(SectionFor(tab).kind, items[selected].nativeInstance);
            else recency.Read(items[selected].id);
            items[selected].activity.unread = false;
        }
        if (listRows > 0) {
            listTop = std::clamp(listTop, (std::max)(0, selected - listRows + 1), selected);
        }
        dirty = true;
    }

    void SelectTab(int next) {
        if (tab == next) return;
        tab = next;
        selected = listTop = textTop = 0;
        QueueCard();
        ReflowText();
        dirty = true;
    }

    void Scroll(int& top, int delta, int count, int rows) {
        const int next = std::clamp(top + delta, 0, (std::max)(0, count - rows));
        dirty |= next != top;
        top = next;
    }

    void Jump(POINT p, Box track, int& top, int count, int rows) {
        if (count <= rows || rows <= 0 || !track.Hit(p)) return;
        const int offset = static_cast<int>(p.y - track.y);
        const int maxTop = count - rows;
        Scroll(top, MulDiv(offset, maxTop, (std::max)(1, track.height - 1)) - top, count, rows);
    }

    void DrawSolid(Box box, unsigned long color) {
        if (box.width <= 0 || box.height <= 0 || !solid.backTex) return;
        Place(solid, box);
        solid.SetColor(Ink(color));
        solid.Blit();
    }

    void DrawCloseButton() {
        const auto ink = closeHovered ? bright : bronze;
        const int size = std::clamp(close.height * 2 / 3, 8, 20);
        const int stroke = size >= 11 ? 2 : 1;
        const int x = close.x + (close.width - size) / 2;
        const int y = close.y + (close.height - size) / 2;
        const int diagonal = size - stroke;
        for (int i = 0; i <= diagonal; ++i) {
            DrawSolid({x + i, y + i, stroke, stroke}, ink);
            DrawSolid({x + diagonal - i, y + i, stroke, stroke}, ink);
        }
    }

public:
    JournalPanel() : zCView(0, 0, 8192, 8192) {
        InitSprite(*this, "G2NRQ_PANEL.TGA", 248);
        InitSprite(solid, "G2NRQ_SOLID.TGA");
        InitSprite(pointer, "G2NRQ_CURSOR.TGA");
    }

    bool Open(oCMenu_Log& menu, bool useArcholosMode) {
        archolos = useArcholosMode;
        if (!screen || !backTex || !screen->GetFont()) return false;
        SetFont(screen->GetFont());
        cyrillic = HasCyrillicCaption(menu);
        topics = ReadTopics();
        available.fill(true);
        if (archolos && !ReadNativeTopics(menu)) return false;
        QuestBook::LatestUnread<Topics> newest;
        for (int i = 0; i < TabCount(); ++i) {
            if (archolos || i != Notes) newest.Search(topics, i);
        }
        if (!newest.Get()) newest.Search(topics, Notes);
        if (const auto activate = newest.Get()) {
            tab = activate->tab;
            selected = activate->row;
            QueueCard();
        }
        if (ogame && ogame->GetWorldTimer()) {
            int day = 0, hour = 0, minute = 0;
            ogame->GetTime(day, hour, minute);
            char time[24]{};
            std::snprintf(time, sizeof(time), "%02d:%02d", hour, minute);
            calendar = Label(L"День ", "Day ") + std::to_string(day) + "    " + time;
        }
        const auto version = MenuText(menu, "MENU_ITEM_VERSION");
        if (!version.empty() && version.find_first_of("\r\n") == std::string::npos) {
            if (!calendar.empty()) calendar += "    ";
            calendar += version;
        }
        if (!Update()) return false;
        // Auto-preview the most recent row, but leave its unread dot until
        // an explicit click, navigation, or confirmation.
        SelectTopic(selected, false);
        return true;
    }

    bool Update() {
        if (!screen || screen->psizex < 480 || screen->psizey < 300) return false;
        const int width = (std::min)(screen->psizex * 94 / 100, screen->psizey * 113 / 100);
        const int height = screen->psizey * 70 / 100;
        const Box next{(screen->psizex - width) / 2, (screen->psizey - height) / 2, width, height};
        if (next != bounds) {
            bounds = next;
            Place(*this, next);
            inset = std::clamp(height / 32, 12, 27);
            line = (std::max)(12, GetFont()->GetFontY()) + 4;
            // Paint once to get the text pane width before wrapping its contents.
            Paint();
            ReflowText();
            dirty = true;
        }
        if (std::exchange(dirty, false)) Paint();
        return true;
    }

    bool CloseAt(POINT p) const { return close.Hit(p); }
    void UpdateNativeCard(zCMenu& menu) {
        if (!std::exchange(cardPending, false) || !NativeTab()) return;
        const auto& section = SectionFor(tab);
        auto* source = FindNativeList(menu, section);
        auto* global = FindInteger(section.selected);
        if (!source || !global || gameScriptDepth != 0 || selected < 0
            || selected >= static_cast<int>(topics[tab].size())) return;
        const int row = topics[tab][selected].nativeRow;
        if (row < 0 || row >= source->m_list.GetNumInList()) return;
        const int function = FindScriptFunction(section.update, zPAR_TYPE_VOID, {});
        if (function < 0) return;

        int previous = 0;
        global->GetValue(previous, 0);
        global->SetValue(row, 0);
        parser->CallFunc(function);
        nativeTitle = MenuText(menu, section.title);
        nativeDetails = QuestBook::DecodeNativeLines(MenuText(menu, section.details));
        auto image = ViewerTexture(menu, section.image);
        auto background = tab == Bounties ? ViewerTexture(menu, section.back) : std::string{};
        global->SetValue(previous, 0);
        if (previous != row && previous >= 0 && previous < source->m_list.GetNumInList()) {
            parser->CallFunc(function);
        }

        cardImage = CardTexture(image);
        cardBack = CardTexture(background);
        ReflowText();
        dirty = true;
    }
    void UpdateHover(std::optional<POINT> p) { closeHovered = p && CloseAt(*p); }

    void Click(POINT p) {
        for (int i = 0; i < TabCount(); ++i) {
            if (tabs[i].Hit(p)) {
                SelectTab(i);
                return;
            }
        }
        const int count = static_cast<int>(topics[tab].size());
        if (count > listRows && listTrack.Hit(p)) {
            Jump(p, listTrack, listTop, count, listRows);
        } else if (list.Hit(p)) {
            const int row = static_cast<int>(p.y - list.y) / line;
            if (row < listRows && listTop + row < count) SelectTopic(listTop + row, true);
        } else {
            Jump(p, textTrack, textTop, static_cast<int>(entryLines.size()), textRows);
        }
    }

    void Wheel(POINT p, int notches) {
        const int delta = -std::clamp(notches, -8, 8) * QuestBook::WheelLines;
        if (list.Hit(p)) Scroll(listTop, delta, static_cast<int>(topics[tab].size()), listRows);
        else if (reading.Hit(p)) Scroll(textTop, delta, static_cast<int>(entryLines.size()), textRows);
    }

    bool Key(int key) {
        // Explicit journal controls win over overlapping gameplay bindings.
        switch (key) {
        case JOY_LEFT: case JOY_POV_LEFT: key = KEY_LEFT; break;
        case JOY_RIGHT: case JOY_POV_RIGHT: key = KEY_RIGHT; break;
        case JOY_UP: case JOY_POV_UP: key = KEY_UP; break;
        case JOY_DOWN: case JOY_POV_DOWN: key = KEY_DOWN; break;
        case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN:
        case KEY_TAB: case KEY_RETURN: case KEY_NUMPADENTER:
        case KEY_HOME: case KEY_END: case KEY_PGUP: case KEY_PGDN: break;
        default:
            if (zinput && key > 0 && key <= 0xFFFF && key != MOUSE_BUTTONLEFT && key != MOUSE_BUTTONRIGHT) {
                const auto bound = [&](unsigned short logical) {
                    return zinput->IsBinded(logical, static_cast<unsigned short>(key)) != 0;
                };
                if (bound(zLOGICKEY_UP)) key = KEY_UP;
                else if (bound(zLOGICKEY_DOWN)) key = KEY_DOWN;
                else if (bound(zLOGICKEY_LEFT) || bound(zLOGICKEY_STRAFELEFT)) key = KEY_LEFT;
                else if (bound(zLOGICKEY_RIGHT) || bound(zLOGICKEY_STRAFERIGHT)) key = KEY_RIGHT;
                else if (bound(zLOGICKEY_ACTION)) key = KEY_RETURN;
            }
            break;
        }
        switch (key) {
        case KEY_LEFT: SelectTab((tab + TabCount() - 1) % TabCount()); break;
        case KEY_RIGHT:
        case KEY_TAB: SelectTab((tab + 1) % TabCount()); break;
        case KEY_UP: SelectTopic(selected - 1, true); break;
        case KEY_DOWN: SelectTopic(selected + 1, true); break;
        case KEY_HOME: SelectTopic(0, true); break;
        case KEY_END: SelectTopic(static_cast<int>(topics[tab].size()) - 1, true); break;
        case KEY_RETURN:
        case KEY_NUMPADENTER: SelectTopic(selected, true); break;
        case KEY_PGUP:
        case KEY_PGDN:
            Scroll(textTop, (key == KEY_PGUP ? -1 : 1) * (std::max)(1, textRows - 1),
                   static_cast<int>(entryLines.size()), textRows);
            break;
        default: return false;
        }
        return true;
    }

    void Blit() override {
        const auto source = zrenderer->GetAlphaBlendSource();
        zrenderer->SetAlphaBlendSource(zRND_ALPHA_SOURCE_MATERIAL);
        zCView::Blit();
        if (cardRect.width > 0) {
            if (cardBack) {
                Place(*cardBack, cardRect);
                cardBack->Blit();
            }
            if (cardImage) {
                const auto info = cardImage->backTex->GetTextureInfo();
                const int width = info.sizeX > 0 && info.sizeY > 0
                    ? (std::min)(cardRect.width, MulDiv(cardRect.height, info.sizeX, info.sizeY)) : cardRect.width;
                const int height = info.sizeX > 0 && info.sizeY > 0
                    ? (std::min)(cardRect.height, MulDiv(width, info.sizeY, info.sizeX)) : cardRect.height;
                Place(*cardImage, {cardRect.x + (cardRect.width - width) / 2,
                                  cardRect.y + (cardRect.height - height) / 2, width, height});
                cardImage->Blit();
            }
        }
        for (const auto& [box, ink] : marks) DrawSolid(box, ink);
        DrawCloseButton();
        zrenderer->SetAlphaBlendSource(source);
    }

    void DrawFallbackCursor(POINT p) {
        if (!pointer.backTex) return;
        const int size = std::clamp(screen->psizey / 42, 16, 48);
        const auto source = zrenderer->GetAlphaBlendSource();
        zrenderer->SetAlphaBlendSource(zRND_ALPHA_SOURCE_MATERIAL);
        Place(pointer, {static_cast<int>(p.x), static_cast<int>(p.y), size, size});
        pointer.Blit();
        zrenderer->SetAlphaBlendSource(source);
    }
};

void ApplyMouseAcquisition() {
    reinterpret_cast<int(__cdecl*)()>(0x004D3D30)();
}

class JournalSession {
    oCMenu_Log& menu;
    JournalPanel panel;
    HWND window = WindowRoot(hWndApp);
    QuestBookMouse::MouseEvents input;
    QuestBookMouse::QuestPointer cursor;
    RECT client{};
    bool cursorActive = false, restoreEngineMouse = false, centerOnOpen = true;
    bool listening = false, leftHeld = false, rightHeld = false;
    bool initialized = false, ready = false, closing = false;
    bool archolos = false, nativeMode = false, toggleHeld = false;

    void RestoreMouse() {
        if (!std::exchange(cursorActive, false)) return;
        cursor.Leave();
        if (std::exchange(restoreEngineMouse, false) && zinput
            && !zinput->GetDeviceEnabled(zINPUT_MOUSE)) {
            zinput->SetDeviceEnabled(zINPUT_MOUSE, TRUE);
            ApplyMouseAcquisition();
        }
    }

    void ToggleNative() {
        nativeMode = !nativeMode;
        if (nativeMode) {
            RestoreMouse();
            input.Stop();
            listening = false;
        }
    }

    std::optional<POINT> ClickAt(std::optional<POINT> event, int button, bool& held) {
        const bool down = (GetAsyncKeyState(button) & 0x8000) != 0;
        const bool pressed = !std::exchange(held, down) && down;
        if (event) return ScreenPoint(client, event);
        POINT position{};
        if (pressed && GetCursorPos(&position)) return ScreenPoint(client, position);
        return std::nullopt;
    }

public:
    explicit JournalSession(oCMenu_Log& menu) : menu(menu) {}

    ~JournalSession() {
        RestoreMouse();
        input.Stop();
    }

    bool HandleKey(oCMenu_Log* owner, int key) {
        if (owner != &menu || !ready || zCMenu::GetActive() != &menu) return false;
        if (archolos && key == KEY_F6) return true; // polled once per press in BeforeFrame
        if (nativeMode) return false;
        if (key == KEY_ESCAPE || (zinput && key > 0 && key <= 0xFFFF
            && zinput->IsBinded(zLOGICKEY_SCREEN_LOG, static_cast<unsigned short>(key)))) {
            closing = true;
            input.Discard();
            return false;
        }
        return closing || panel.Key(key);
    }

    void BeforeFrame(zCMenu* owner) {
        if (owner != &menu || zCMenu::GetActive() != &menu || !ready) return;
        if (archolos) {
            const bool down = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            const bool pressed = !std::exchange(toggleHeld, down) && down;
            if (pressed && !closing && menu.m_exitState == zCMenu::NONE && HasFocus(window)) ToggleNative();
            if (nativeMode) return;
        }
        if (input.TakeFocusLoss() || !HasFocus(window)) {
            RestoreMouse();
            input.Discard();
        }
        if (closing || menu.m_exitState != zCMenu::NONE || !zinput
            || !HasFocus(window) || !ClientBounds(window, client)) return;
        if (!cursorActive) {
            if (!listening) listening = input.Start(window);
            restoreEngineMouse = zinput->GetDeviceEnabled(zINPUT_MOUSE) != 0;
            if (restoreEngineMouse) {
                zinput->SetDeviceEnabled(zINPUT_MOUSE, FALSE);
                if (!G2NRMouse::ReleaseGothicMouse()) ApplyMouseAcquisition();
            }
            cursor.Enter(window, client, std::exchange(centerOnOpen, false));
            leftHeld = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            rightHeld = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            cursorActive = true;
        }
        const auto events = input.Take();
        const auto click = ClickAt(events.leftClick, VK_LBUTTON, leftHeld);
        if (ClickAt(events.rightClick, VK_RBUTTON, rightHeld) || (click && panel.CloseAt(*click))) {
            closing = true;
            menu.HandleEvent(KEY_ESCAPE);
            return;
        }
        if (click) panel.Click(*click);
        if (archolos) panel.UpdateNativeCard(menu);
        if (const auto wheel = ScreenPoint(client, events.wheelPosition); wheel && events.wheel) {
            panel.Wheel(*wheel, events.wheel);
        }
    }

    bool ReplaceDraw(zCView* native) {
        if (native != menu.m_pWindow || nativeMode) return false;
        if (ready && (closing || menu.m_exitState == zCMenu::BACK)) return true;
        if (zCMenu::GetActive() != &menu || !menu.m_screenInitDone) return false;
        if (!initialized) {
            initialized = true;
            const auto schema = DetectSchema(menu);
            if (schema == MenuSchema::UnrecognizedNative) return false;
            archolos = schema == MenuSchema::NativeCards;
            if (archolos) toggleHeld = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            ready = panel.Open(menu, archolos);
        }
        if (!ready || !panel.Update()) return false;
        POINT position{};
        const auto point = cursorActive && HasFocus(window) && GetCursorPos(&position)
            ? ScreenPoint(client, position) : std::nullopt;
        panel.UpdateHover(point);
        panel.DrawItems();
        if (point) {
            CURSORINFO systemCursor{};
            systemCursor.cbSize = sizeof(systemCursor);
            if (!GetCursorInfo(&systemCursor) || !(systemCursor.flags & CURSOR_SHOWING) || !systemCursor.hCursor) {
                panel.DrawFallbackCursor(*point);
            }
        }
        return true;
    }
};

JournalSession* activeJournal = nullptr;

void __fastcall AddEntry(oCLogTopic*, const zSTRING&);
auto AddEntryHook = Union::CreateHook(
    SIGNATURE_OF(&oCLogTopic::AddEntry), &AddEntry, Union::HookType::Hook_Detours);

void __fastcall AddEntry(oCLogTopic* topic, const zSTRING& entry) {
    const int before = topic->m_lstEntries.GetNumInList();
    AddEntryHook(topic, entry);
    if (!restoreDepth) recency.Record(topic, before, topic->m_lstEntries.GetNumInList());
}

void __fastcall ClearLog(oCLogManager*);
auto ClearLogHook = Union::CreateHook(
    SIGNATURE_OF(&oCLogManager::Clear), &ClearLog, Union::HookType::Hook_Detours);

void __fastcall ClearLog(oCLogManager* manager) {
    if (worldTransitionDepth) recency.ClearClassic();
    else recency.Clear();
    nativeEvents = {};
    ClearLogHook(manager);
}

void __fastcall UnarchiveLog(oCLogManager*, zCArchiver&);
auto UnarchiveLogHook = Union::CreateHook(
    SIGNATURE_OF(&oCLogManager::Unarchive), &UnarchiveLog, Union::HookType::Hook_Detours);

void __fastcall UnarchiveLog(oCLogManager* manager, zCArchiver& source) {
    ScopedDepth restore(restoreDepth);
    recency.Clear();
    nativeEvents = {};
    UnarchiveLogHook(manager, source);
}

// The NoTR 2.6 engine binds Log_SetTopicStatus to this cdecl external
// (verified at its registration in DefineExternals). Snapshot around it:
// do not pop VM arguments a second time and never overwrite game status.
int __cdecl SetTopicStatus();
auto SetTopicStatusHook = Union::CreateHook(
    reinterpret_cast<void*>(0x006E3F10), &SetTopicStatus, Union::HookType::Hook_Detours);

int __cdecl SetTopicStatus() {
    if (restoreDepth) return SetTopicStatusHook();
    using State = decltype(oCLogTopic::m_enuStatus);
    std::vector<std::pair<const oCLogTopic*, State>> before;
    const auto& list = oCLogManager::GetLogManager().m_lstTopics;
    for (auto* node = list.GetNextInList(); node; node = node->GetNextInList()) {
        const auto* topic = node->GetData();
        if (topic && topic->m_enuSection == oCLogTopic::zELogSection_Missions) {
            before.emplace_back(topic, topic->m_enuStatus);
        }
    }
    const int result = SetTopicStatusHook();
    // Engine external changes a status in place, never creates/deletes topics.
    for (const auto& [topic, old] : before) {
        const auto now = GetCategory(*topic);
        if (now && *now != Notes) recency.RecordStatus(topic, old, topic->m_enuStatus);
    }
    return result;
}

void __fastcall LoadSave(oCGame*, void*, int, int);
auto LoadSaveHook = Union::CreateHook(
    SIGNATURE_OF(&oCGame::LoadSavegame), &LoadSave, Union::HookType::Hook_Detours);

void __fastcall LoadSave(oCGame* game, void* edx, int slot, int loadGlobals) {
    if (!loadGlobals) { // world transition, not a loaded timeline
        ScopedDepth transition(worldTransitionDepth);
        LoadSaveHook(game, edx, slot, loadGlobals);
        return;
    }
    ScopedDepth restore(restoreDepth);
    recency.Clear();
    nativeEvents = {};
    LoadSaveHook(game, edx, slot, loadGlobals);
    PrimeRestoredNative();
}

void __fastcall ExecuteScript(zCParser*, void*, int);

// Patch only the single E8 used by Daedalus's BL instruction. The executable's
// original function must remain intact: Ikarus installs a SEH handler by
// writing to DoStack+3. Detouring that prologue breaks the real Archolos VM.
// Union's broad Hook_CallPatch redirects *all* references to a target; here
// only the verified internal instruction is ours.
class ScriptBranchObserver {
    static constexpr std::uintptr_t site = 0x007924FF;
    static constexpr std::array<unsigned char, 5> original{0xE8, 0x5C, 0xF4, 0xFF, 0xFF};
    std::array<unsigned char, 5> replacement = original;
    bool installed = false;

    static bool Write(const std::array<unsigned char, 5>& bytes) {
        auto* target = reinterpret_cast<void*>(site);
        DWORD previous = 0;
        if (!VirtualProtect(target, bytes.size(), PAGE_EXECUTE_READWRITE, &previous)) return false;
        std::memcpy(target, bytes.data(), bytes.size());
        FlushInstructionCache(GetCurrentProcess(), target, bytes.size());
        DWORD ignored = 0;
        VirtualProtect(target, bytes.size(), previous, &ignored);
        return true;
    }

public:
    ScriptBranchObserver() {
        // mov eax,[esp+54h]; push eax; mov ecx,ebp; call DoStack; push ebx
        constexpr unsigned char known[]{0x8B, 0x44, 0x24, 0x54, 0x50, 0x8B, 0xCD,
                                       0xE8, 0x5C, 0xF4, 0xFF, 0xFF, 0x53};
        const auto* probe = reinterpret_cast<const void*>(site - 7);
        if (!Union::HookProvider::CanHookThisSpace() || !ReadableRange(probe, sizeof known)
            || std::memcmp(probe, known, sizeof known) != 0) return;
        static_assert(sizeof(std::uintptr_t) == 4, "NoTR engine call is x86");
        const auto relative = reinterpret_cast<std::uintptr_t>(&ExecuteScript) - (site + 5);
        std::memcpy(replacement.data() + 1, &relative, sizeof relative);
        installed = Write(replacement);
    }

    bool IsInstalled() const {
        return installed && std::memcmp(reinterpret_cast<const void*>(site),
                                        replacement.data(), replacement.size()) == 0;
    }

    ~ScriptBranchObserver() {
        if (IsInstalled()) Write(original);
    }
};
ScriptBranchObserver scriptBranchObserver;

bool NativeObserverAvailable() { return scriptBranchObserver.IsInstalled(); }

void __fastcall ExecuteScript(zCParser* scripts, void*, int pc) {
    if (scripts != parser || !scripts->compiled || !scripts->stack.stack) {
        scripts->DoStack(pc);
        return;
    }
    ScopedDepth executing(gameScriptDepth);
    if (restoreDepth) {
        scripts->DoStack(pc);
        return;
    }
    nativeEvents.Resolve(*scripts);
    // Observe real script events, not an enumeration of what's in a save.
    // The local (last int parameter) belongs to this function and survives
    // return. No nested parser::CallFunc or VM stack manipulation here.
    const NativeEvents::Callback* callback = nullptr;
    const NativeSection* section = nullptr;
    auto revision = QuestBook::NativeRevision::Discovered;
    if (pc == nativeEvents.bestiary.address) {
        callback = &nativeEvents.bestiary;
        section = &bestiarySection;
    } else if (pc == nativeEvents.bountyBegin.address) {
        callback = &nativeEvents.bountyBegin;
        section = &bountySection;
    } else if (pc == nativeEvents.bountyReady.address) {
        callback = &nativeEvents.bountyReady;
        section = &bountySection;
        revision = QuestBook::NativeRevision::Ready;
    }
    auto* instance = callback ? callback->instance : nullptr;
    scripts->DoStack(pc);
    if (instance) {
        int id = 0;
        instance->GetValue(id, 0);
        if (IsNativeInstance(id, *section)) recency.RecordNative(section->kind, id, revision);
    }
}

void __fastcall ShowJournal(oCLogScreen*, void*);
auto ShowJournalHook = Union::CreateHook(
    SIGNATURE_OF(&oCLogScreen::Show), &ShowJournal, Union::HookType::Hook_Detours);

void __fastcall ShowJournal(oCLogScreen* self, void* edx) {
    if (!self->m_pLogMenu || !screen || activeJournal) {
        ShowJournalHook(self, edx);
        return;
    }
    JournalSession journal(*self->m_pLogMenu);
    activeJournal = &journal;
    ShowJournalHook(self, edx);
    activeJournal = nullptr;
}

void __fastcall Frame(zCMenu*, void*, int);
auto FrameHook = Union::CreateHook(
    SIGNATURE_OF(&zCMenu::HandleFrame), &Frame, Union::HookType::Hook_Detours);

void __fastcall Frame(zCMenu* self, void* edx, int render) {
    if (activeJournal) activeJournal->BeforeFrame(self);
    FrameHook(self, edx, render);
}

int __fastcall HandleKey(oCMenu_Log*, void*, int);
auto KeyHook = Union::CreateHook(
    SIGNATURE_OF(&oCMenu_Log::HandleEvent), &HandleKey, Union::HookType::Hook_Detours);

int __fastcall HandleKey(oCMenu_Log* self, void* edx, int key) {
    if (activeJournal && activeJournal->HandleKey(self, key)) return TRUE;
    return KeyHook(self, edx, key);
}

void __fastcall Draw(zCView*, void*);
auto DrawHook = Union::CreateHook(
    SIGNATURE_OF(&zCView::DrawItems), &Draw, Union::HookType::Hook_Detours);

void __fastcall Draw(zCView* self, void* edx) {
    if (!activeJournal || !activeJournal->ReplaceDraw(self)) DrawHook(self, edx);
}

} // namespace
} // namespace GOTHIC_NAMESPACE
