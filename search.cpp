#include "gui/world_canvas.h"
#include "vendor/republic_ui_api.h"
#include "gui/menu_style.h"
#include "gui/ui_locale.h"
#include "gui/profile_check.h"
#include "engine/c3d_abi.h"
#include "vendor/tesmio_api.h"
#include "search_profile.h"
#include "game_abi.h"
#include "match.h"

extern "C" {
int _fltused = 0;
__declspec(dllimport) void* GetProcessHeap();
__declspec(dllimport) void* HeapAlloc(void*, unsigned, size_t);
__declspec(dllimport) int HeapFree(void*, unsigned, void*);
__declspec(dllimport) unsigned long long GetTickCount64();
__declspec(dllimport) int QueryPerformanceCounter(long long*);
__declspec(dllimport) int QueryPerformanceFrequency(long long*);
__declspec(dllimport) unsigned long CharLowerBuffW(wchar_t*, unsigned long);
}

extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int);

namespace {
using Object = unsigned char*;
namespace found = stock_search;
namespace profile = wrsr_profile;
const TsmHost* host;
const WrsrGuiMenuStyleApi* style;
const WrsrGuiLocaleApi* locale;

template<class T> const T& field(const void* p, unsigned offset)
{
    return *reinterpret_cast<const T*>(static_cast<const unsigned char*>(p) + offset);
}

template<class Fn> Fn native(unsigned rva) { return reinterpret_cast<Fn>(host->exeBase + rva); }
const wchar_t* text(const wchar_t* en, const wchar_t* ru)
{
    return locale && locale->isRussian && locale->isRussian() ? ru : en;
}

template<size_t N> unsigned copy(wchar_t (&target)[N], const wchar_t* source)
{
    unsigned i = 0;
    if (source) for (; i + 1 < N && source[i]; ++i) target[i] = source[i];
    if (i && target[i - 1] >= 0xd800 && target[i - 1] <= 0xdbff) --i;
    target[i] = 0;
    return i;
}

template<size_t N> void fold(wchar_t (&target)[N], const wchar_t* source)
{
    const unsigned length = copy(target, source);
    if (length) CharLowerBuffW(target, length);
}

enum class Kind { Building, Vehicle };
enum class Filter { All, Buildings, Vehicles };

struct List {
    const Object* begin;
    const Object* end;

    size_t size() const
    {
        const auto start = reinterpret_cast<size_t>(begin);
        const auto finish = reinterpret_cast<size_t>(end);
        return start && finish >= start && (finish - start) % sizeof(Object) == 0
            ? (finish - start) / sizeof(Object) : 0;
    }
    bool same(List other) const { return begin == other.begin && end == other.end; }
};

List objects(const void* game, Kind kind)
{
    return field<List>(game, kind == Kind::Building ? found::buildings : found::vehicles);
}

struct Entry {
    Object object;
    Object definition;
    unsigned slot;
    Kind kind;
    wchar_t name[128];
    wchar_t foldedName[128];
    wchar_t model[112];
    wchar_t foldedModel[112];
    const wchar_t* category;
    unsigned long long letterMask;
};

Entry* entries;
unsigned* results;
unsigned* buckets;
unsigned capacity, count, matches, selection;
List indexedBuildings{}, indexedVehicles{};
unsigned long long indexedAt;
long long ticksPerSecond;
bool open, indexReady;
Filter filter;
wchar_t query[97]{};
unsigned queryLength;

long long timestamp()
{
    long long value = 0;
    QueryPerformanceCounter(&value);
    return value;
}

unsigned micros(long long from)
{
    return ticksPerSecond ? static_cast<unsigned>((timestamp() - from) * 1000000 / ticksPerSecond) : 0;
}

const wchar_t* gameString(int id)
{
    return id >= 0 ? field<wrsr::c3d::LanguageGetString>(host->exeBase, profile::get_string_rva)(
        host->exeBase + profile::language_rva, id) : nullptr;
}

bool reserve(unsigned requested)
{
    if (requested <= capacity) return true;
    unsigned limit = capacity ? capacity : 256;
    while (limit < requested) limit *= 2;
    void* heap = GetProcessHeap();
    auto* data = static_cast<Entry*>(HeapAlloc(heap, 0, sizeof(Entry) * limit));
    auto* order = static_cast<unsigned*>(HeapAlloc(heap, 0, sizeof(unsigned) * 5ull * limit));
    if (!data || !order) {
        if (data) HeapFree(heap, 0, data);
        if (order) HeapFree(heap, 0, order);
        return false;
    }
    if (entries) HeapFree(heap, 0, entries);
    if (results) HeapFree(heap, 0, results);
    entries = data;
    results = order;
    capacity = limit;
    buckets = order + limit;
    return true;
}

const wchar_t* category(Object definition, Kind kind)
{
    if (!definition) return kind == Kind::Building ? L"building" : L"vehicle";
    if (kind == Kind::Building) {
        const unsigned type = field<unsigned>(definition, found::building_type);
        if (type < sizeof(found::buildingCategories) / sizeof(*found::buildingCategories) &&
            *found::buildingCategories[type]) return found::buildingCategories[type];
        return L"building";
    }
    // The model name is indexed separately. These terms name transport classes.
    switch (field<unsigned>(definition, found::vehicle_type)) {
        case 1: return L"road vehicle";
        case 2: return L"road service vehicle";
        case 3: return L"rail wagon train";
        case 4: return L"rail locomotive train";
        case 5: return L"rail service train";
        case 6: return L"ship boat";
        case 7: return L"cableway cabin";
        case 8: return L"airplane aircraft";
        case 9: return L"container";
        case 10: return L"helicopter aircraft";
        default: return L"vehicle";
    }
}

Object definitionOf(Object object, Kind kind)
{
    return field<Object>(object, kind == Kind::Building ? found::building_definition : found::vehicle_definition);
}

void indexList(void* game, List list, Kind kind, unsigned length)
{
    for (unsigned i = 0; i < length; ++i) {
        Object object = list.begin[i];
        if (!object) continue;
        Object definition = definitionOf(object, kind);
        auto& entry = entries[count++];
        entry.object = object;
        entry.definition = definition;
        entry.slot = i;
        entry.kind = kind;
        const wchar_t* name;
        if (kind == Kind::Building) {
            native<found::BuildingDisplayName>(found::building_name)(game, object, 256, true, false);
            name = reinterpret_cast<const wchar_t*>(static_cast<Object>(game) + found::name_buffer);
        } else {
            name = native<found::VehicleDisplayName>(found::vehicle_name)(game, object, 256);
        }
        const bool hasName = name && *name;
        if (hasName) copy(entry.name, name);
        const wchar_t* model = definition ? gameString(field<int>(definition,
            kind == Kind::Building ? found::building_model : found::vehicle_model)) : nullptr;
        entry.category = category(definition, kind);
        if (!hasName) copy(entry.name, model && *model ? model : entry.category);
        copy(entry.model, model && *model ? model : entry.category);
        fold(entry.foldedName, entry.name);
        fold(entry.foldedModel, entry.model);
        entry.letterMask = search::letters(entry.foldedName) | search::letters(entry.foldedModel) |
                           search::letters(entry.category);
    }
}

bool rebuild(void* game)
{
    const auto started = timestamp();
    indexedBuildings = objects(game, Kind::Building);
    indexedVehicles = objects(game, Kind::Vehicle);
    const auto b = indexedBuildings.size();
    const auto v = indexedVehicles.size();
    indexedAt = GetTickCount64();
    count = 0;
    if (b >= (1u << 24) || v >= (1u << 24) || !reserve(static_cast<unsigned>(b + v))) return false;
    indexList(game, indexedBuildings, Kind::Building, static_cast<unsigned>(b));
    indexList(game, indexedVehicles, Kind::Vehicle, static_cast<unsigned>(v));
    host->log("republic search  indexed %u buildings and %u vehicles in %u us",
        static_cast<unsigned>(b), static_cast<unsigned>(v), micros(started));
    return true;
}

void searchIndex(Object retain = nullptr)
{
    const auto started = timestamp();
    wchar_t folded[97];
    fold(folded, query);
    const auto mask = search::letters(folded);
    unsigned lengths[4]{};
    matches = 0;
    selection = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto& entry = entries[i];
        if ((filter == Filter::Buildings && entry.kind != Kind::Building) ||
            (filter == Filter::Vehicles && entry.kind != Kind::Vehicle)) continue;
        const unsigned rank = search::rank(entry.foldedName, entry.foldedModel, entry.category,
                                            entry.letterMask, folded, mask);
        if (rank < 4) buckets[rank * capacity + lengths[rank]++] = i;
    }
    for (unsigned rank = 0; rank < 4; ++rank) {
        for (unsigned i = 0; i < lengths[rank]; ++i) {
            const unsigned index = buckets[rank * capacity + i];
            if (retain && entries[index].object == retain) selection = matches;
            results[matches++] = index;
        }
    }
    if (*query) host->log("republic search  query matched %u of %u objects in %u us", matches, count, micros(started));
}

struct Box { float x, y, w, h; };
struct Layout {
    Box paper, input, filters[3], close, previous, next;
    float rowTop, rowHeight, unit;
    unsigned rows;
    Box row(unsigned i) const { return {input.x, rowTop + i * rowHeight, input.w, rowHeight}; }
};

Layout layout(const WrsrGuiMenuFrame& frame)
{
    const float unit = frame.height / 760.f;
    const float width = frame.width < 660 * unit ? frame.width * .94f : 660 * unit;
    const float x = (frame.width - width) / 2;
    const float y = frame.height * .12f;
    const float h = frame.height * .73f;
    const float left = x + 20 * unit;
    const float inner = width - 40 * unit;
    const float filterWidth = (inner - 12 * unit) / 3;
    const float rowTop = y + 126 * unit;
    const float rowHeight = 31 * unit;
    const float footer = y + h - 48 * unit;
    return {{x, y, width, h}, {left, y + 49 * unit, inner, 34 * unit},
        {{left, y + 92 * unit, filterWidth, 25 * unit},
         {left + filterWidth + 6 * unit, y + 92 * unit, filterWidth, 25 * unit},
         {left + (filterWidth + 6 * unit) * 2, y + 92 * unit, filterWidth, 25 * unit}},
        {x + width - 58 * unit, y + 4 * unit, 40 * unit, 40 * unit},
        {left, footer, 38 * unit, 38 * unit}, {left + 44 * unit, footer, 38 * unit, 38 * unit},
        rowTop, rowHeight, unit, static_cast<unsigned>((footer - rowTop) / rowHeight)};
}

bool over(const WrsrGuiMenuFrame& frame, Box box)
{
    return frame.pointerX >= box.x && frame.pointerX < box.x + box.w &&
           frame.pointerY >= box.y && frame.pointerY < box.y + box.h;
}

bool focus(void* game, const Entry& entry)
{
    const auto list = objects(game, entry.kind);
    const auto length = list.size();
    if (entry.slot < length && list.begin[entry.slot] == entry.object) {
        if (definitionOf(entry.object, entry.kind) != entry.definition) return false;
    } else {
        bool foundObject = false;
        for (size_t i = 0; i < length; ++i) {
            if (list.begin[i] == entry.object && definitionOf(entry.object, entry.kind) == entry.definition) {
                foundObject = true;
                break;
            }
        }
        if (!foundObject) return false;
    }
    // Ordinary buildings need a type definition. Infrastructure under construction
    // uses the alternative route in the stock camera helper.
    if (entry.kind == Kind::Building && !entry.definition && !field<Object>(entry.object, 0x5d0)) return false;
    native<found::FocusObject>(found::focus)(game, entry.object,
        entry.kind == Kind::Building ? found::FocusKind::Building : found::FocusKind::Vehicle);
    host->log("republic search  centered on %s in slot %u",
        entry.kind == Kind::Building ? "building" : "vehicle", entry.slot);
    return true;
}

const WrsrRepublicUiApi* republicUi = nullptr;
bool repOpen = false;
bool repJustOpened = false;
bool repPrevF = false;
char repQueryUtf8[256]{};

void w2u8(const wchar_t* src, char* out, unsigned outSize)
{
    unsigned o = 0;
    if (!out || !outSize) return;
    if (src) {
        for (unsigned i = 0; src[i]; ++i) {
            const unsigned cp = static_cast<unsigned short>(src[i]);
            if (cp < 0x80u) {
                if (o + 1 >= outSize) break;
                out[o++] = static_cast<char>(cp);
            } else if (cp < 0x800u) {
                if (o + 2 >= outSize) break;
                out[o++] = static_cast<char>(0xc0u | (cp >> 6));
                out[o++] = static_cast<char>(0x80u | (cp & 0x3fu));
            } else {
                if (o + 3 >= outSize) break;
                out[o++] = static_cast<char>(0xe0u | (cp >> 12));
                out[o++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3fu));
                out[o++] = static_cast<char>(0x80u | (cp & 0x3fu));
            }
        }
    }
    out[o] = '\0';
}

unsigned u82w(const char* src, wchar_t* out, unsigned outSize)
{
    unsigned o = 0;
    if (!out || !outSize) return 0;
    const auto* p = reinterpret_cast<const unsigned char*>(src);
    while (p && *p && o + 1 < outSize) {
        unsigned cp = 0;
        if (*p < 0x80u) { cp = *p++; }
        else if ((*p & 0xe0u) == 0xc0u && p[1]) { cp = ((*p & 0x1fu) << 6) | (p[1] & 0x3fu); p += 2; }
        else if ((*p & 0xf0u) == 0xe0u && p[1] && p[2]) { cp = ((*p & 0x0fu) << 12) | ((p[1] & 0x3fu) << 6) | (p[2] & 0x3fu); p += 3; }
        else { ++p; continue; }
        out[o++] = static_cast<wchar_t>(cp);
    }
    out[o] = 0;
    return o;
}

void appendS(char* out, unsigned& o, unsigned cap, const char* s)
{
    while (s && *s && o + 1 < cap) out[o++] = *s++;
    out[o] = '\0';
}

void appendU(char* out, unsigned& o, unsigned cap, unsigned v)
{
    char rev[16];
    unsigned n = 0;
    do { rev[n++] = static_cast<char>('0' + (v % 10)); v /= 10; } while (v && n < sizeof(rev));
    while (n && o + 1 < cap) out[o++] = rev[--n];
    out[o] = '\0';
}

int republicIsOpen(void*)
{
    const bool ctrl = (GetAsyncKeyState(0x11) & 0x8000) != 0;
    const bool fDown = (GetAsyncKeyState('F') & 0x8000) != 0;
    if (ctrl && fDown && !repPrevF) {
        repOpen = !repOpen;
        if (repOpen) {
            repJustOpened = true;
            repQueryUtf8[0] = '\0';
            queryLength = 0;
            query[0] = 0;
            filter = Filter::All;
            indexReady = rebuild(host->exeBase + 0xa1ef20u);
            searchIndex();
        }
    }
    repPrevF = fDown;
    return repOpen ? 1 : 0;
}

void republicDraw(void*, const WrsrRepublicUiFrame* f, int* openFlag)
{
    if (!f || !WRSR_REPUBLIC_UI_HAS(f, inputText)) return;
    if (f->isEscapePressed()) {
        repOpen = false;
        if (openFlag) *openFlag = 0;
        return;
    }
    const bool ru = (locale && locale->isRussian()) ||
                    (WRSR_REPUBLIC_UI_HAS(republicUi, isRussianLocale) && republicUi->isRussianLocale());
    if (repJustOpened) {
        f->setKeyboardFocusHere();
        repJustOpened = false;
    }
    int enterPressed = 0;
    if (f->inputText(ru ? "Поиск" : "Search", repQueryUtf8, sizeof(repQueryUtf8), &enterPressed)) {
        queryLength = u82w(repQueryUtf8, query, static_cast<unsigned>(sizeof(query) / sizeof(*query)));
        searchIndex();
    }
    const auto filterBtn = [&](const char* label, Filter target) {
        if (f->smallButton(label)) {
            filter = target;
            searchIndex();
        }
    };
    filterBtn(ru ? "Все" : "All", Filter::All);
    f->sameLine();
    filterBtn(ru ? "Здания" : "Buildings", Filter::Buildings);
    f->sameLine();
    filterBtn(ru ? "Транспорт" : "Vehicles", Filter::Vehicles);
    f->sameLine();
    char countBuf[64];
    countBuf[0] = '\0';
    unsigned co = 0;
    appendS(countBuf, co, sizeof(countBuf), ru ? "Найдено: " : "Results: ");
    appendU(countBuf, co, sizeof(countBuf), matches);
    f->textDisabled(countBuf);
    f->separator();

    void* game = host->exeBase + 0xa1ef20u;
    if (enterPressed && matches > 0) {
        if (focus(game, entries[results[0]])) {
            repOpen = false;
            if (openFlag) *openFlag = 0;
            return;
        }
    }
    if (f->beginChild("search_results", 0.f, 340.f, 1)) {
        const unsigned limit = matches < 250 ? matches : 250;
        for (unsigned i = 0; i < limit; ++i) {
            const auto& entry = entries[results[i]];
            char nameUtf8[192], modelUtf8[192], rowBuf[420];
            nameUtf8[0] = modelUtf8[0] = rowBuf[0] = '\0';
            w2u8(entry.name, nameUtf8, sizeof(nameUtf8));
            w2u8(entry.model, modelUtf8, sizeof(modelUtf8));
            unsigned ro = 0;
            appendS(rowBuf, ro, sizeof(rowBuf), nameUtf8);
            if (modelUtf8[0]) {
                appendS(rowBuf, ro, sizeof(rowBuf), "  [");
                appendS(rowBuf, ro, sizeof(rowBuf), modelUtf8);
                appendS(rowBuf, ro, sizeof(rowBuf), "]");
            }
            f->pushId(static_cast<int>(i));
            if (f->selectable(rowBuf, 0)) {
                focus(game, entry);
                repOpen = false;
                if (openFlag) *openFlag = 0;
            }
            f->popId();
        }
        if (matches > limit) f->textDisabled(ru ? "Уточните запрос..." : "Refine search to see more...");
    }
    f->endChild();
    if (openFlag && !*openFlag) repOpen = false;
}

unsigned update(void*, void* game, const WrsrGuiWorldFrame* world)
{
    if (WRSR_REPUBLIC_UI_HAS(republicUi, isActive) && republicUi->isActive()) {
        open = false;
        return 0;
    }
    constexpr unsigned consume = WRSR_GUI_WORLD_CONSUME_CLICK | WRSR_GUI_WORLD_CONSUME_KEYS;
    const auto& frame = world->canvas;
    const bool ctrl = world->keyDown(0x1d) || world->keyDown(0x9d);
    if (ctrl && world->keyPressed(0x21)) {
        open = !open;
        if (!open) return consume;
        queryLength = 0;
        query[0] = 0;
        filter = Filter::All;
        indexReady = rebuild(game);
        searchIndex();
    }
    if (!open || frame.width < 1 || frame.height < 1) return 0;
    const auto ui = layout(frame);
    if (!ui.rows) return 0;
    if (frame.escapePressed || (frame.clicked && over(frame, ui.close))) {
        open = false;
        return consume;
    }
    bool changed = false;
    if (frame.clicked && !over(frame, ui.paper)) {
        open = false;
        return consume;
    }
    if (ctrl && world->keyPressed(0x1e)) {
        queryLength = 0;
        changed = true;
    }
    bool enter = world->keyPressed(0x1c) || world->keyPressed(0x9c);
    for (wchar_t ch; (ch = world->readCharacter()) != 0;) {
        if (ch == 27) {
            open = false;
            return consume;
        }
        if (ch == 13) enter = true;
        else if (ch == 1) {
            queryLength = 0;
            changed = true;
        } else if (ch == 8 && queryLength) {
            --queryLength;
            if (queryLength && query[queryLength] >= 0xdc00 && query[queryLength] <= 0xdfff &&
                query[queryLength - 1] >= 0xd800 && query[queryLength - 1] <= 0xdbff) --queryLength;
            changed = true;
        } else if (ch >= 32 && ch != 127 && queryLength + 1 < sizeof(query) / sizeof(*query)) {
            query[queryLength++] = ch;
            changed = true;
        }
    }
    if (frame.clicked) {
        for (unsigned i = 0; i < 3; ++i) {
            if (over(frame, ui.filters[i])) {
                filter = static_cast<Filter>(i);
                changed = true;
            }
        }
    }
    query[queryLength] = 0;
    const bool stale = !indexedBuildings.same(objects(game, Kind::Building)) ||
                       !indexedVehicles.same(objects(game, Kind::Vehicle)) ||
                       GetTickCount64() - indexedAt > 3000;
    if (stale) {
        const Object retain = !changed && matches ? entries[results[selection]].object : nullptr;
        indexReady = rebuild(game);
        searchIndex(retain);
    } else if (changed) searchIndex();

    if (matches) {
        if (world->keyPressed(0xc8) && selection) --selection;
        if (world->keyPressed(0xd0) && selection + 1 < matches) ++selection;
        const unsigned pageStart = selection / ui.rows * ui.rows;
        if ((world->keyPressed(0xc9) || (frame.clicked && over(frame, ui.previous))) && pageStart)
            selection = pageStart - ui.rows;
        if ((world->keyPressed(0xd1) || (frame.clicked && over(frame, ui.next))) && pageStart + ui.rows < matches)
            selection = pageStart + ui.rows;
        bool activate = enter;
        if (frame.clicked) {
            for (unsigned i = 0; i < ui.rows && pageStart + i < matches; ++i) {
            if (over(frame, ui.row(i))) {
                    selection = pageStart + i;
                    activate = true;
                    break;
                }
            }
        }
        if (activate && focus(game, entries[results[selection]])) {
            open = false;
            return consume;
        }
    }
    return WRSR_GUI_WORLD_DRAW | consume;
}

void fill(const WrsrGuiMenuFrame& frame, Box box, unsigned color)
{
    frame.fill(box.x, box.y, box.w, box.h, color);
}

void line(const WrsrGuiMenuFrame& frame, Box box, float unit, const wchar_t* label, unsigned color)
{
    wchar_t buffer[148];
    const unsigned budget = box.w > 0 ? static_cast<unsigned>(box.w / (8 * unit)) : 0;
    if (budget < 2) return;
    const unsigned length = copy(buffer, label);
    if (length > budget) {
        unsigned last = budget - 1;
        if (buffer[last - 1] >= 0xd800 && buffer[last - 1] <= 0xdbff) --last;
        buffer[last] = L'…';
        buffer[last + 1] = 0;
    }
    frame.text(box.x, box.y, color, buffer);
}

template<size_t N> void appendNumber(wchar_t (&out)[N], unsigned& at, unsigned value)
{
    wchar_t reversed[10];
    unsigned length = 0;
    do {
        reversed[length++] = static_cast<wchar_t>(L'0' + value % 10);
        value /= 10;
    } while (value);
    while (length && at + 1 < N) out[at++] = reversed[--length];
    out[at] = 0;
}

void draw(void*, void*, const WrsrGuiWorldFrame* world)
{
    const auto& frame = world->canvas;
    const auto ui = layout(frame);
    const float u = ui.unit;
    constexpr unsigned kInk = 0xff352619;
    constexpr unsigned kRed = 0xff823c2e;
    constexpr unsigned kWhite = 0xffffffff;
    const auto& p = ui.paper;
    if (!style->draw(WRSR_GUI_MENU_PAPER, p.x, p.y, p.w, p.h, kWhite))
        fill(frame, p, 0xfff3e8d3);
    style->heading(p.x + p.w / 2, p.y + 16 * u, text(L"Map search", L"Поиск по карте"));
    fill(frame, ui.input, 0xfffcf5e6);
    fill(frame, {ui.input.x, ui.input.y + ui.input.h - u, ui.input.w, u}, kRed);
    line(frame, {ui.input.x + 9 * u, ui.input.y + 8 * u, ui.input.w - 18 * u, ui.input.h}, u,
        *query ? query : text(L"Name or type", L"Название или тип"), *query ? kInk : kRed);
    const wchar_t* labels[]{text(L"All", L"Все"), text(L"Buildings", L"Здания"), text(L"Vehicles", L"Транспорт")};
    for (unsigned i = 0; i < 3; ++i) {
        const auto box = ui.filters[i];
        const bool selected = i == static_cast<unsigned>(filter);
        fill(frame, box, selected ? kRed : over(frame, box) ? 0xffdfc6a4 : 0xffecdbc2);
        line(frame, {box.x + 9 * u, box.y + 5 * u, box.w - 18 * u, box.h}, u, labels[i], selected ? kWhite : kInk);
    }
    line(frame, {ui.close.x + 12 * u, ui.close.y + 13 * u, 20 * u, 20 * u}, u, L"×", kWhite);
    const unsigned first = selection / ui.rows * ui.rows;
    if (!matches) {
        line(frame, ui.row(0), u, indexReady ? text(L"No matching buildings or vehicles", L"Совпадений нет")
                                           : text(L"Could not build the map index", L"Не удалось построить список"), kRed);
    }
    for (unsigned i = 0; i < ui.rows && first + i < matches; ++i) {
        const auto& result = entries[results[first + i]];
        const auto row = ui.row(i);
        const bool selected = first + i == selection;
        fill(frame, row, selected ? 0xffad6148 : over(frame, row) ? 0xffe8cfae :
            (i % 2 ? 0xfff1e2c9 : 0xfff5ead6));
        const float nameWidth = row.w * .61f;
        line(frame, {row.x + 9 * u, row.y + 7 * u, nameWidth - 16 * u, row.h}, u,
            result.name, selected ? kWhite : kInk);
        line(frame, {row.x + nameWidth, row.y + 7 * u, row.w - nameWidth - 7 * u, row.h}, u,
            result.model, selected ? kWhite : kRed);
    }
    const unsigned previousTint = first ? kWhite : 0x60ffffff;
    const unsigned nextTint = first + ui.rows < matches ? kWhite : 0x60ffffff;
    style->draw(WRSR_GUI_MENU_PREVIOUS, ui.previous.x, ui.previous.y, ui.previous.w, ui.previous.h, previousTint);
    style->draw(WRSR_GUI_MENU_NEXT, ui.next.x, ui.next.y, ui.next.w, ui.next.h, nextTint);
    wchar_t status[80];
    unsigned at = copy(status, text(L"Results  ", L"Найдено  "));
    appendNumber(status, at, matches);
    line(frame, {ui.next.x + 54 * u, ui.next.y + 12 * u, ui.input.w - 98 * u, 24 * u}, u, status, kInk);
}

bool supported()
{
    if (!wrsr::detail::profileMatches(host)) return false;
    for (const auto& guard : found::guards) {
        if (guard.rva >= host->exeSize || guard.size > host->exeSize - guard.rva) return false;
        for (unsigned i = 0; i < guard.size; ++i)
            if (host->exeBase[guard.rva + i] != guard.bytes[i]) return false;
    }
    return true;
}
}

extern "C" __declspec(dllexport) const char TsmPluginTargetVersion[] = "0.4.6";
extern "C" __declspec(dllexport) unsigned TsmPluginApiVersion() { return TSM_API_VERSION; }

extern "C" __declspec(dllexport) int TsmPluginInit(const TsmHost* loader, TsmPluginInfo* info)
{
    host = loader;
    info->name = "Republic Search";
    info->version = "0.1.0";
    if (supported()) return 0;
    host->log("republic search  regenerate the map search profile for this game build");
    return 1;
}

extern "C" __declspec(dllexport) int TsmPluginStart()
{
    const auto* world = static_cast<const WrsrGuiWorldCanvasApi*>(
        host->consume(WRSR_GUI_WORLD_CANVAS_SERVICE, WRSR_GUI_WORLD_CANVAS_VERSION));
    style = static_cast<const WrsrGuiMenuStyleApi*>(
        host->consume(WRSR_GUI_MENU_STYLE_SERVICE, WRSR_GUI_MENU_STYLE_VERSION));
    locale = static_cast<const WrsrGuiLocaleApi*>(
        host->consume(WRSR_GUI_LOCALE_SERVICE, WRSR_GUI_LOCALE_VERSION));
    if (locale && locale->size < sizeof(*locale)) locale = nullptr;
    republicUi = static_cast<const WrsrRepublicUiApi*>(
        host->consume(WRSR_REPUBLIC_UI_SERVICE, WRSR_REPUBLIC_UI_VERSION));

    QueryPerformanceFrequency(&ticksPerSecond);
    bool registeredRepublic = false;
    if (WRSR_REPUBLIC_UI_HAS(republicUi, addOverlay)) {
        static constexpr WrsrRepublicUiOverlay overlay{
            sizeof(WrsrRepublicUiOverlay), "republic_search.overlay", "Republic Search (Ctrl+F)",
            540.f, 440.f, nullptr, republicIsOpen, republicDraw,
        };
        registeredRepublic = republicUi->addOverlay(&overlay) != 0;
        if (registeredRepublic) host->log("republic search  registered native overlay with Republic UI");
    }
    bool registeredFoundry = false;
    if (world && world->size >= sizeof(*world) && world->add &&
        style && style->size >= sizeof(*style) && style->draw && style->heading) {
        registeredFoundry = world->add(nullptr, update, draw) != 0;
    }
    if (!registeredRepublic && !registeredFoundry) {
        host->log("republic search  requires Republic UI or Panel Foundry world canvas service");
        return 1;
    }
    return 0;
}
