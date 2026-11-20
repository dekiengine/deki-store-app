#include "StoreApp.h"

#include "BitmapFont.h"
#include "DekiInput.h"
#include "FocusSystem.h"
#include "Keys.h"
#include "Sprite.h"

#include "store/StoreFiles.h"
#include "store/StoreKeys.h"

#include <deki/LogSystem.h>
#include <deki/Time.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <system_error>
#include <utility>

namespace
{
// The screen is laid out at 320 x 240 and drawn larger on a larger screen.
constexpr float kWidth = 320.0f;
constexpr float kHeight = 240.0f;
constexpr float kPixelsPerMeter = 16.0f;
constexpr float kMargin = 14.0f;

// The tabs: words along the top, a short bar under the one picked.
constexpr float kTabY = 8.0f;
constexpr float kTabH = 16.0f;
constexpr float kTabX[4] = { 14.0f, 41.0f, 86.0f, 124.0f };
constexpr float kTabW[4] = { 17.0f, 35.0f, 28.0f, 48.0f };
constexpr float kBarY = 26.0f;
constexpr float kBarW = 12.0f;

// The app picked: its picture as a card on the right, and what it is, its
// name and what it does to the left of it.
constexpr int kCardW = 140;
constexpr int kCardH = 105;
constexpr float kCardX = kWidth - kMargin + 2 - kCardW;
constexpr float kCardY = 40.0f;
constexpr float kInfoW = kCardX - 10 - kMargin;
constexpr float kKindY = 46.0f;
constexpr float kNameY = 58.0f;
constexpr float kNameLineH = 26.0f;  // a long name takes two lines, and the rest moves down
constexpr float kSummaryY = kNameY + kNameLineH + 2;

// The search: a box at the top right, the whole top bar while it is used,
// and the keyboard that slides up over the foot of the shelf.
constexpr float kSearchY = 6.0f;
constexpr float kSearchH = 20.0f;
constexpr float kSearchSmallW = 92.0f;
constexpr float kKeysTop = 146.0f;  // the keyboard's panel
constexpr float kKeysW = 300.0f;
constexpr float kKeysH = 86.0f;

// The row of pictures along the foot. The one picked is larger; their feet
// line up.
constexpr float kTilesX = kMargin;
constexpr float kTilesW = kWidth - 2 * kMargin;
constexpr float kTilesBottom = 212.0f;
constexpr int kTileW = 58;
constexpr int kTileH = 44;
constexpr int kBigW = 72;
constexpr int kBigH = 54;
constexpr float kTileGap = 8.0f;
constexpr float kTilePeek = 30.0f;  // of the next one, kept on the screen
constexpr int kTileSlots = 7;       // what fits on the screen, and one coming in

// The buttons' names along the very foot, for the handheld.
constexpr float kHintY = 222.0f;
constexpr float kHintH = 12.0f;

constexpr int kPagePictureW = 136;
constexpr int kPagePictureH = 102;

constexpr float kToastY = 218.0f;
constexpr float kToastH = 20.0f;
constexpr float kToastMs = 4000.0f;  // how long a message stays

// How the pictures are shown.
const Store::PictureStyle kCardStyle{ kCardW, kCardH, 12 };
const Store::PictureStyle kTileStyle{ kTileW, kTileH, 9 };
const Store::PictureStyle kBigTileStyle{ kBigW, kBigH, 10 };
const Store::PictureStyle kPageStyle{ kPagePictureW, kPagePictureH, 12 };

const Deki::Color kBg(9, 10, 15);
const Deki::Color kText(246, 247, 250);
const Deki::Color kSoft(190, 196, 210);
const Deki::Color kDim(128, 136, 156);
const Deki::Color kTabOff(150, 156, 172);
const Deki::Color kAccent(82, 140, 255);
const Deki::Color kAccentLight(150, 185, 255);
const Deki::Color kGreen(64, 200, 130);
const Deki::Color kRed(240, 96, 96);
const Deki::Color kButton(40, 44, 58);
const Deki::Color kLight(240, 242, 248);
const Deki::Color kInk(12, 14, 20);
const Deki::Color kWait(24, 28, 40);
const Deki::Color kToast(38, 45, 72);
const Deki::Color kControl(26, 29, 40);  // the search box
const Deki::Color kPanel(17, 19, 27);    // under the keyboard
const Deki::Color kKeyCap(46, 50, 64);
const Deki::Color kKeySpecial(31, 34, 46);
const uint8_t kDefaultGlow[3] = { 22, 26, 40 };

const char* const kTabNames[4] = { "All", "Games", "Apps", "Installed" };

// The device this build is for. A computer build is an RG40XX H.
#ifndef DEKI_STORE_DEVICE
#define DEKI_STORE_DEVICE "anbernic-rg40xxh"
#endif

// Each group's own place on the screen, in pixels: its children are laid out
// from there, wherever the group moves.
std::map<const Deki::Object*, std::pair<float, float>> g_Origins;

// `color` a little over the background, as a solid colour: a tinted button,
// without drawing anything see-through.
Deki::Color Mixed(const Deki::Color& color, float amount)
{
    const Deki::Color under(16, 18, 26);
    const auto mix = [amount](uint8_t a, uint8_t b) { return static_cast<uint8_t>(a + (b - a) * amount); };
    return Deki::Color(mix(under.r, color.r), mix(under.g, color.g), mix(under.b, color.b));
}

// `text` on one line of about `chars` characters: what does not fit ends in
// "...", cut between characters.
std::string OneLine(const std::string& text, size_t chars)
{
    if (text.size() <= chars)
    {
        return text;
    }
    size_t cut = chars - 3;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
    {
        --cut;
    }
    while (cut > 0 && text[cut - 1] == ' ')
    {
        --cut;
    }
    return text.substr(0, cut) + "...";
}

// `text` in lower case, for a search that does not mind case. Letters past
// ASCII are left as they are.
std::string Lower(const std::string& text)
{
    std::string lower = text;
    for (char& c : lower)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return lower;
}

// How many lines `text` takes in its box, or a lot when one word is wider
// than the box. One when its font is not loaded yet.
int LinesOf(const Deki2D::TextComponent* text)
{
    const Deki2D::BitmapFont* font = text->font.Get();
    if (!font || text->text.empty())
    {
        return 1;
    }
    const int32_t boxWidth = static_cast<int32_t>(text->GetWidth() * kPixelsPerMeter);
    const std::vector<std::string> lines = text->WrapTextWithFont(font);
    for (const std::string& line : lines)
    {
        if (font->MeasureWidth(line.c_str()) > boxWidth)
        {
            return 99;
        }
    }
    return std::max(1, static_cast<int>(lines.size()));
}

std::string SizeText(uint32_t bytes)
{
    char text[32];
    if (bytes >= 1024 * 1024)
    {
        std::snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024.0));
    }
    else
    {
        std::snprintf(text, sizeof(text), "%u KB", (bytes + 1023) / 1024);
    }
    return text;
}

int Percent(const Store::JobStatus& job)
{
    return job.total > 0 ? static_cast<int>(100.0 * job.received / job.total) : 0;
}

// Eases `value` to `target`: most of the way in about a tenth of a second,
// at any frame rate.
void Ease(float& value, float target, float deltaMs, float precision = 0.25f)
{
    const float k = 1.0f - std::exp(-deltaMs / 60.0f);
    value += (target - value) * k;
    if (std::fabs(target - value) < precision)
    {
        value = target;
    }
}

// Where the store keeps its things, and the card's Roms/APPS. On the handheld
// the store runs from its own folder in Roms/APPS. In the editor's Play view
// both are in a folder of the computer's temp space, and the store is the one
// served from this computer.
struct Places
{
    std::string data;
    std::string apps;
    std::string host;
};

Places PlacesForThisBuild()
{
    Places places;
#ifdef DEKI_EDITOR
    std::error_code ec;
    const std::string temp = Store::TextOf(std::filesystem::temp_directory_path(ec) / "deki-store-app");
    places.data = temp + "/store-data";
    places.apps = temp + "/test-card/Roms/APPS";
    places.host = "http://127.0.0.1:8000";
#else
    places.data = "store-data";
    places.apps = "..";
    places.host = "https://store.dekiengine.com";
#endif
    // A file beside the store can point it at another host: a store served
    // from a computer, to try things. The catalog is signed, so a host can
    // only fail to serve; it cannot make the store install anything else.
    std::string host;
    if (Store::ReadFile("store-host.txt", 256, host))
    {
        while (!host.empty() &&
               (host.back() == '\n' || host.back() == '\r' || host.back() == ' ' || host.back() == '/'))
        {
            host.pop_back();
        }
        if (host.rfind("http://", 0) == 0 || host.rfind("https://", 0) == 0)
        {
            places.host = host;
        }
    }
    return places;
}
}  // namespace

StoreApp::~StoreApp()
{
    if (m_Listening)
    {
        DekiInput::DekiInput::UnregisterEventCallback(m_InputCallback);
    }
    // The model first: its threads use the network and the installer.
    m_Model.reset();
    m_Pictures.reset();
    g_Origins.clear();
}

// ---------------------------------------------------------------- making

Deki::Object* StoreApp::MakeObject(const char* name, Deki::Object* parent)
{
    // A new object is one of the scene's top objects, and stays one when it
    // gets a parent: it would be drawn on its own, outside its parent's clip
    // and whether its parent shows or not. So it leaves that list first.
    Deki::Scene* scene = GetOwner()->GetOwnerScene();
    Deki::Object* object = scene->CreateDekiObject(name);
    scene->RemoveObject(object);
    object->SetParent(parent);
    return object;
}

void StoreApp::Place(Deki::Object* object, float x, float y)
{
    // From screen pixels, (0, 0) at the top left, to meters from the parent,
    // y up. A parent that is not a group sits at the middle of the screen.
    const auto origin = g_Origins.find(object->GetParent());
    const float ox = origin != g_Origins.end() ? origin->second.first : kWidth / 2;
    const float oy = origin != g_Origins.end() ? origin->second.second : kHeight / 2;
    object->SetLocalPosition((x - ox) / kPixelsPerMeter, (oy - y) / kPixelsPerMeter);
}

Deki::Object* StoreApp::MakeGroup(const char* name, Deki::Object* parent, float x, float y)
{
    Deki::Object* object = MakeObject(name, parent);
    Place(object, x, y);
    g_Origins[object] = { x, y };
    return object;
}

Deki2D::ShapeComponent* StoreApp::MakeShape(Deki::Object* parent, float x, float y, float w, float h,
                                            const Deki::Color& color, float radius, int order)
{
    Deki::Object* object = MakeObject("Shape", parent);
    Place(object, x + w / 2, y + h / 2);
    auto* shape = object->AddComponent<Deki2D::ShapeComponent>();
    shape->kind = Deki2D::ShapeKind::Rectangle;
    shape->SetSize(w / kPixelsPerMeter, h / kPixelsPerMeter);
    shape->cornerRadius = radius / kPixelsPerMeter;
    shape->color = color;
    shape->SetSortingOrder(order);
    return shape;
}

Deki2D::ShapeComponent* StoreApp::MakeRing(Deki::Object* parent, float x, float y, float w, float h,
                                           const Deki::Color& color, float radius, float line, int order)
{
    Deki2D::ShapeComponent* ring = MakeShape(parent, x, y, w, h, color, radius, order);
    ring->lineWidth = line / kPixelsPerMeter;
    return ring;
}

Deki2D::TextComponent* StoreApp::MakeText(Deki::Object* parent, Deki2D::TextComponent* size, float x, float y, float w,
                                          float h, const Deki::Color& color, Deki2D::TextAlign align, int order)
{
    Deki::Object* object = MakeObject("Text", parent);
    Place(object, x + w / 2, y + h / 2);
    auto* text = object->AddComponent<Deki2D::TextComponent>();
    text->font = size->font;
#ifdef DEKI_EDITOR
    // In the editor a text picks the baked font by its own size.
    text->fontSize = size->fontSize;
#endif
    text->SetWidth(w / kPixelsPerMeter);
    text->SetHeight(h / kPixelsPerMeter);
    text->SetAlign(align);
    text->SetVerticalAlign(Deki2D::TextVerticalAlign::Middle);
    text->SetColor(color);
    text->SetSortingOrder(order);
    return text;
}

Deki2D::SpriteComponent* StoreApp::MakePicture(Deki::Object* parent, float x, float y, int order)
{
    Deki::Object* object = MakeObject("Picture", parent);
    Place(object, x, y);
    auto* picture = object->AddComponent<Deki2D::SpriteComponent>();
    picture->SetSortingOrder(order);
    return picture;
}

Deki2D::GradientComponent* StoreApp::MakeGlow(Deki::Object* parent, int order)
{
    // The whole screen, dark, with a soft glow coming down from the top. Top
    // to bottom rather than round: on a 16-bit screen a round one shows its
    // steps as rings, and dithering them looks grainy.
    Deki::Object* object = MakeGroup("Glow", parent, kWidth / 2, kHeight / 2);
    auto* glow = object->AddComponent<Deki2D::GradientComponent>();
    glow->SetArea(kWidth / kPixelsPerMeter, kHeight / kPixelsPerMeter);
    glow->SetLinearGradient(1.5707964f);
    glow->SetDithering(Deki2D::GradientDitherMode::None);
    glow->SetSortingOrder(order);
    SetGlowColour(glow, kDefaultGlow);
    return glow;
}

void StoreApp::SetGlowColour(Deki2D::GradientComponent* glow, const uint8_t rgb[3])
{
    // The colour at the top, fading to the background by two thirds down.
    glow->stopCount = 3;
    glow->stop1Position = 0.0f;
    glow->stop1Color = Deki::Color(rgb[0], rgb[1], rgb[2]);
    glow->stop2Position = 0.66f;
    glow->stop2Color = kBg;
    glow->stop3Position = 1.0f;
    glow->stop3Color = kBg;
}

StoreApp::Button StoreApp::MakeButton(Deki::Object* parent, float x, float y, float w, float h, int order)
{
    Button button;
    button.root = MakeGroup("Button", parent, kWidth / 2, kHeight / 2);
    button.back = MakeShape(button.root, x, y, w, h, kLight, h / 2, order);
    button.fill = MakeShape(button.root, x, y, w, h, kAccent, h / 2, order + 1);
    button.label = MakeText(button.root, labelText.Get(), x, y, w, h, kInk, Deki2D::TextAlign::Center, order + 2);
    button.ring = MakeRing(button.root, x - 3, y - 3, w + 6, h + 6, kText, h / 2 + 3, 2, order + 3);
    button.fill->GetOwner()->SetActive(false);
    button.ring->GetOwner()->SetActive(false);
    button.x = x;
    button.y = y;
    button.w = w;
    button.h = h;
    return button;
}

void StoreApp::Resize(Button& b, float x, float w)
{
    if (x == b.x && w == b.w)
    {
        return;
    }
    b.x = x;
    b.w = w;
    const float cx = (b.x + b.w / 2 - kWidth / 2) / kPixelsPerMeter;
    const float cy = (kHeight / 2 - (b.y + b.h / 2)) / kPixelsPerMeter;
    b.back->GetOwner()->SetLocalPosition(cx, cy);
    b.label->GetOwner()->SetLocalPosition(cx, cy);
    b.ring->GetOwner()->SetLocalPosition(cx, cy);
    b.back->SetSize(b.w / kPixelsPerMeter, b.h / kPixelsPerMeter);
    b.ring->SetSize((b.w + 6) / kPixelsPerMeter, (b.h + 6) / kPixelsPerMeter);
    b.label->SetWidth(b.w / kPixelsPerMeter);
}

StoreApp::Hint StoreApp::MakeHint(Deki::Object* parent, const char* letter, float w, int order)
{
    // A round key for a face button, a rounded one for a shoulder button.
    Hint hint;
    hint.key = MakeShape(parent, 0, kHintY, w, kHintH, kLight, w > kHintH ? 4.0f : kHintH / 2, order);
    hint.letter = MakeText(parent, labelText.Get(), 0, kHintY, w, kHintH, kInk, Deki2D::TextAlign::Center, order + 1);
    hint.letter->SetText(letter);
    hint.label =
        MakeText(parent, smallText.Get(), 0, kHintY - 2, 60, kHintH + 4, kSoft, Deki2D::TextAlign::Left, order);
    return hint;
}

void StoreApp::BuildHeader()
{
    for (int i = 0; i < 4; ++i)
    {
        // A little wider than the word, so it never wraps.
        m_TabTexts[i] = MakeText(m_Shelf, labelText.Get(), kTabX[i] - 4, kTabY, kTabW[i] + 8, kTabH, kTabOff,
                                 Deki2D::TextAlign::Center, 22);
        m_TabTexts[i]->SetText(kTabNames[i]);
    }
    m_TabBar = MakeShape(m_Shelf, kTabX[0] + (kTabW[0] - kBarW) / 2, kBarY, kBarW, 3, kText, 1.5f, 22);
}

void StoreApp::BuildShelf()
{
    // The background, glowing faintly in the picked app's colour.
    m_Glow = MakeGlow(m_Shelf, -30);

    // The picked app's picture as a card: the one before under the one now,
    // which fades in, over a frame that shows while it loads.
    m_Info = MakeGroup("Info", m_Shelf, kWidth / 2, kHeight / 2);
    MakeShape(m_Info, kCardX, kCardY, kCardW, kCardH, kWait, 12, 1);
    for (int i = 0; i < 2; ++i)
    {
        m_Heroes[i] = MakePicture(m_Info, kCardX + kCardW / 2.0f, kCardY + kCardH / 2.0f, 2 + i);
        m_Heroes[i]->GetOwner()->SetActive(false);
    }

    // What it is, to the left of it. Everything else is on its page, which
    // pressing it opens.
    Deki2D::TextComponent* name = heroText.Get() ? heroText.Get() : largeText.Get();
    m_Kind = MakeText(m_Info, labelText.Get(), kMargin, kKindY, kInfoW, 12, kAccentLight, Deki2D::TextAlign::Left, 4);
    m_Name = MakeText(m_Info, name, kMargin, kNameY, kInfoW + 8, kNameLineH, kText, Deki2D::TextAlign::Left, 4);
    m_Name->SetVerticalAlign(Deki2D::TextVerticalAlign::Top);
    m_Summary = MakeText(m_Info, smallText.Get(), kMargin, kSummaryY, kInfoW, 56, kSoft, Deki2D::TextAlign::Left, 4);
    m_Summary->SetVerticalAlign(Deki2D::TextVerticalAlign::Top);

    // The row of pictures, each made at the top left and moved as a whole.
    m_Tiles.resize(kTileSlots);
    for (Tile& tile : m_Tiles)
    {
        tile.root = MakeGroup("Tile", m_Shelf, 0, 0);
        tile.frame = MakeShape(tile.root, 0, 0, kTileW, kTileH, kWait, 9, 2);
        tile.picture = MakePicture(tile.root, kTileW / 2.0f, kTileH / 2.0f, 3);
        tile.dot = MakeShape(tile.root, kTileW - 9, 3, 6, 6, kAccent, 3, 4);
        tile.root->SetActive(false);
    }
    m_TileRing = MakeRing(m_Shelf, 0, 0, kBigW + 6, kBigH + 6, kText, 13, 2, 6);

    // The buttons' names along the foot: a key and what it does, from `x`.
    m_Hints = MakeGroup("Hints", m_Shelf, kWidth / 2, kHeight / 2);
    const auto hint = [this](Deki::Object* parent, const char* letter, const char* label, float x, float keyW)
    {
        const Hint made = MakeHint(parent, letter, keyW, 4);
        made.label->SetText(label);
        Place(made.key->GetOwner(), x + keyW / 2, kHintY + kHintH / 2);
        Place(made.letter->GetOwner(), x + keyW / 2, kHintY + kHintH / 2);
        Place(made.label->GetOwner(), x + keyW + 4 + 30, kHintY + kHintH / 2);
        return made;
    };
    hint(m_Hints, "A", "Open", kMargin, kHintH);
    hint(m_Hints, "Y", "Search", kMargin + 58, kHintH);
    // L R Tabs, or B Clear while the shelf shows what a search found.
    m_TabsHint = MakeGroup("TabsHint", m_Hints, kWidth / 2, kHeight / 2);
    hint(m_TabsHint, "L", "", kWidth - kMargin - 64, 14).label->GetOwner()->SetActive(false);
    hint(m_TabsHint, "R", "Tabs", kWidth - kMargin - 47, 14);
    m_ClearHint = MakeGroup("ClearHint", m_Hints, kWidth / 2, kHeight / 2);
    hint(m_ClearHint, "B", "Clear", kWidth - kMargin - 45, kHintH);
    m_ClearHint->SetActive(false);

    m_Empty =
        MakeText(m_Shelf, bodyText.Get(), kMargin, 90, kWidth - 2 * kMargin, 40, kDim, Deki2D::TextAlign::Center, 4);
}

void StoreApp::UseFont(Deki2D::TextComponent* text, Deki2D::TextComponent* size) const
{
    if (!text || !size)
    {
        return;
    }
    text->font = size->font;
#ifdef DEKI_EDITOR
    text->fontSize = size->fontSize;  // in the editor a text picks the baked font by its own size
#endif
}

void StoreApp::BuildSearch()
{
    // The box and the keyboard are the scene's, so the editor made their
    // parts; here they move into the shelf and take the store's look.
    Deki2D::TextareaComponent* box = searchBox.Get();
    Deki2D::KeyboardComponent* keys = keyboard.Get();
    if (!box || !keys)
    {
        DEKI_LOG_ERROR("StoreApp: set searchBox and keyboard to the scene's text box and keyboard");
        return;
    }
    box->GetOwner()->SetParent(m_Shelf);
    box->placeholder = "Search";
    box->maxLength = 32;
    box->oneLine = true;
    box->isEnabled = false;  // the arrows on the shelf must not reach it
    box->height = kSearchH / kPixelsPerMeter;
    box->SyncParts();
    for (Deki::Object* part : box->GetOwner()->GetChildren())
    {
        const std::string& name = part->GetName();
        if (auto* shape = part->GetComponent<Deki2D::ShapeComponent>())
        {
            shape->color = name == "Box" ? kControl : kAccent;
            if (name == "Box" || name == "Focus")
            {
                shape->cornerRadius = kSearchH / 2 / kPixelsPerMeter;
            }
            shape->SetSortingOrder(name == "Box" ? 20 : 23);
        }
        if (auto* text = part->GetComponent<Deki2D::TextComponent>())
        {
            UseFont(text, smallText.Get());
            text->SetColor(name == "Placeholder" ? kDim : kText);
            text->SetSortingOrder(22);
        }
    }
    box->AddOnTextChangedCallback(
        [this](const std::string& text)
        {
            m_Search = text;
            m_Selected = 0;
            m_TileScroll = 0;
            m_TileScrollShown = 0;
        });
    box->AddOnSubmitCallback([this](const std::string&) { StopTyping(); });

    // The keyboard, on a panel of its own that slides up from the foot.
    m_Keys = MakeGroup("Keys", m_Shelf, kWidth / 2, kHeight / 2);
    m_KeysBack = MakeShape(m_Keys, 0, kKeysTop, kWidth, kHeight - kKeysTop + 14, kPanel, 14, 70);
    keys->GetOwner()->SetParent(m_Keys);
    keys->width = kKeysW / kPixelsPerMeter;
    keys->height = kKeysH / kPixelsPerMeter;
    keys->isEnabled = false;
    keys->SyncParts();
    Place(keys->GetOwner(), kWidth / 2, kKeysTop + 4 + kKeysH / 2);
    for (Deki::Object* part : keys->GetOwner()->GetChildren())
    {
        const std::string& name = part->GetName();
        if (auto* shape = part->GetComponent<Deki2D::ShapeComponent>())
        {
            if (name == "Caps")
            {
                shape->color = kKeyCap;
            }
            else if (name == "Specials")
            {
                shape->color = kKeySpecial;
            }
            shape->SetSortingOrder(name == "Press" ? 72 : 71);
        }
        if (auto* text = part->GetComponent<Deki2D::TextComponent>())
        {
            UseFont(text, labelText.Get());
            text->SetColor(kText);
            text->SetSortingOrder(73);
        }
    }
    m_Keys->SetActive(false);
}

void StoreApp::BuildPage()
{
    // The page has a background of its own and is drawn over the shelf, which
    // shows beside it while it slides in.
    m_Page = MakeGroup("Page", m_Root, kWidth / 2, kHeight / 2);
    m_PageGlow = MakeGlow(m_Page, 50);
    MakeText(m_Page, labelText.Get(), kMargin, 8, 80, 20, kSoft, Deki2D::TextAlign::Left, 54)->SetText("< Store");
    const float py = 34;
    m_PageFrame = MakeShape(m_Page, kMargin, py, kPagePictureW, kPagePictureH, kWait, 12, 53);
    m_PagePicture = MakePicture(m_Page, kMargin + kPagePictureW / 2.0f, py + kPagePictureH / 2.0f, 54);
    const float x = kMargin + kPagePictureW + 12;
    const float w = kWidth - kMargin - x;
    m_PageName = MakeText(m_Page, largeText.Get(), x, py - 2, w, 26, kText, Deki2D::TextAlign::Left, 54);
    m_PageDeveloper = MakeText(m_Page, smallText.Get(), x, py + 24, w, 14, kAccentLight, Deki2D::TextAlign::Left, 54);
    m_PageFacts = MakeText(m_Page, smallText.Get(), x, py + 38, w, 14, kDim, Deki2D::TextAlign::Left, 54);
    m_PageChip = MakeShape(m_Page, x, py + 58, 86, 18, Mixed(kGreen, 0.2f), 9, 53);
    m_PageChipText = MakeText(m_Page, smallText.Get(), x, py + 58, 86, 18, kGreen, Deki2D::TextAlign::Center, 54);
    m_PageSummary =
        MakeText(m_Page, bodyText.Get(), kMargin, 146, kWidth - 2 * kMargin, 40, kSoft, Deki2D::TextAlign::Left, 54);
    m_PageSummary->SetVerticalAlign(Deki2D::TextVerticalAlign::Top);
    m_Buttons[0] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26, 61);
    m_Buttons[1] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26, 61);
}

void StoreApp::Start()
{
    if (!smallText.Get() || !labelText.Get() || !bodyText.Get() || !titleText.Get() || !largeText.Get())
    {
        DEKI_LOG_ERROR(
            "StoreApp: set smallText, labelText, bodyText, titleText and largeText to the scene's hidden texts");
        return;
    }
    for (Deki2D::TextComponent* size :
         { smallText.Get(), labelText.Get(), bodyText.Get(), titleText.Get(), largeText.Get(), heroText.Get() })
    {
        if (size)
        {
            size->GetOwner()->SetActive(false);
        }
    }

    // The store itself.
    const Places places = PlacesForThisBuild();
    const Store::DeviceProfile* device = Store::FindDevice(DEKI_STORE_DEVICE);
    if (!device)
    {
        DEKI_LOG_ERROR("StoreApp: no device %s in the store's list", DEKI_STORE_DEVICE);
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(Store::PathOf(places.data), ec);
    std::filesystem::create_directories(Store::PathOf(places.apps), ec);
    Store::StoreConfig config;
    config.dataFolder = places.data;
    config.host = places.host;
    config.device = *device;
    config.keys = Store::TrustedKeys(config.keyCount);
    config.minimumSequence = Store::kMinimumSequence;
    m_Net = std::make_unique<Store::DekiHttpNet>();
    m_Installer = std::make_unique<Store::AnbernicInstall>(places.apps);
    m_Model = std::make_unique<Store::StoreModel>(config, *m_Net, *m_Installer);
    m_Pictures = std::make_unique<Store::PictureCache>(*m_Net, places.host);
    DEKI_LOG_INFO("StoreApp: %s, host %s, data %s", device->name.c_str(), places.host.c_str(), places.data.c_str());

    // The screens.
    m_Root = MakeGroup("Store", GetOwner(), kWidth / 2, kHeight / 2);
    std::copy(kDefaultGlow, kDefaultGlow + 3, m_GlowShown);
    std::copy(kDefaultGlow, kDefaultGlow + 3, m_PageGlowShown);
    m_Shelf = MakeGroup("Shelf", m_Root, kWidth / 2, kHeight / 2);
    BuildHeader();
    BuildShelf();
    BuildSearch();
    BuildPage();

    m_Toast = MakeGroup("Toast", m_Root, kWidth / 2, kHeight / 2);
    m_ToastBack = MakeShape(m_Toast, kMargin, kToastY, kWidth - 2 * kMargin, kToastH, kToast, kToastH / 2, 80);
    m_ToastText = MakeText(m_Toast, smallText.Get(), kMargin + 10, kToastY, kWidth - 2 * kMargin - 20, kToastH, kText,
                           Deki2D::TextAlign::Center, 81);
    m_ToastBar = MakeShape(m_Toast, kMargin + 11, kToastY + kToastH - 4, 1, 2, kAccent, 1, 82);
    m_Toast->SetActive(false);

    m_InputCallback =
        DekiInput::DekiInput::RegisterEventCallback([this](const DekiInput::InputEvent& event) { OnInput(event); });
    m_Listening = true;
    m_Model->Start();
}

// ---------------------------------------------------------------- the row

float StoreApp::TileX(int index) const
{
    // Every picture is small but the one picked, which pushes the rest along.
    const float x = static_cast<float>(index) * (kTileW + kTileGap);
    return index > m_Selected ? x + (kBigW - kTileW) : x;
}

float StoreApp::TilesWidth() const
{
    const int count = static_cast<int>(m_Rows.size());
    return count == 0 ? 0.0f : TileX(count - 1) + (count - 1 == m_Selected ? kBigW : kTileW);
}

int StoreApp::TileAt(float x) const
{
    // `x` is from the start of the row.
    const int count = static_cast<int>(m_Rows.size());
    for (int i = 0; i < count; ++i)
    {
        const float w = i == m_Selected ? kBigW : kTileW;
        if (x >= TileX(i) - kTileGap / 2 && x < TileX(i) + w + kTileGap / 2)
        {
            return i;
        }
    }
    return -1;
}

// ---------------------------------------------------------------- showing

void StoreApp::SetText(Deki2D::TextComponent* text, const std::string& value)
{
    if (text->text != value)
    {
        text->SetText(value);
    }
}

void StoreApp::SetPicture(Deki2D::SpriteComponent* picture, Deki2D::Sprite* sprite)
{
    // Set every frame: a sprite made at run time is dropped by the asset
    // system when it reloads, and is simply set again.
    if (picture->sprite.Get() != sprite)
    {
        picture->sprite = sprite;
    }
}

void StoreApp::SetShown(Deki::Object* object, bool shown)
{
    if (object->IsActive() != shown)
    {
        object->SetActive(shown);
    }
}

std::vector<Store::AppRow> StoreApp::VisibleRows() const
{
    // A search looks through every app, whatever the tab, by its name and
    // its maker.
    const std::string search = Lower(m_Search);
    std::vector<Store::AppRow> rows;
    for (const Store::AppRow& row : m_Model->Rows())
    {
        const bool gone = row.state == Store::AppState::Gone;
        if (!search.empty())
        {
            if (!gone && (Lower(row.name).find(search) != std::string::npos ||
                          Lower(row.developer).find(search) != std::string::npos))
            {
                rows.push_back(row);
            }
            continue;
        }
        const bool show = m_Tab == Tab::All     ? !gone
                          : m_Tab == Tab::Games ? row.isGame && !gone
                          : m_Tab == Tab::Apps  ? !row.isGame && !gone
                                                : row.state != Store::AppState::Available;
        if (show)
        {
            rows.push_back(row);
        }
    }
    return rows;
}

Store::AppRow StoreApp::PageRow() const
{
    Store::AppRow row;
    if (!m_Model->Row(m_PageShown, row))
    {
        row.id.clear();
    }
    return row;
}

Deki2D::Sprite* StoreApp::PictureFor(const Store::AppRow& row, const Store::PictureStyle& style)
{
    if (!row.app || row.app->screenshots.empty())
    {
        return nullptr;
    }
    return m_Pictures->Get(row.app->screenshots.front(), style);
}

void StoreApp::ShowGlow(Deki2D::GradientComponent* glow, const Store::AppRow* row, uint8_t shown[3])
{
    // The background glows faintly in the colour of the app's picture.
    uint8_t colour[3] = { kDefaultGlow[0], kDefaultGlow[1], kDefaultGlow[2] };
    uint8_t average[3];
    if (row && row->app && !row->app->screenshots.empty() && m_Pictures->Colour(row->app->screenshots.front(), average))
    {
        const uint8_t bg[3] = { kBg.r, kBg.g, kBg.b };
        for (int i = 0; i < 3; ++i)
        {
            colour[i] = static_cast<uint8_t>(average[i] * 0.32f + bg[i] * 0.68f);
        }
    }
    if (!std::equal(colour, colour + 3, shown))
    {
        std::copy(colour, colour + 3, shown);
        SetGlowColour(glow, colour);
    }
}

void StoreApp::ShowHeader(float deltaMs)
{
    // The search takes the whole bar while it is used.
    const bool tabs = !m_Typing && m_Search.empty();
    SetShown(m_TabBar->GetOwner(), tabs);
    for (Deki2D::TextComponent* text : m_TabTexts)
    {
        SetShown(text->GetOwner(), tabs);
    }
    const int tab = static_cast<int>(m_Tab);
    const float target = kTabX[tab] + kTabW[tab] / 2;
    if (m_BarX < 0)
    {
        m_BarX = target;
    }
    Ease(m_BarX, target, deltaMs);
    Place(m_TabBar->GetOwner(), m_BarX, kBarY + 1.5f);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i]->SetColor(i == tab ? kText : kTabOff);
    }
}

void StoreApp::ShowHero(const Store::AppRow* row, float deltaMs)
{
    // A new picture fades in over the one before once it has come. An app
    // with no picture fades to the background.
    Deki2D::Sprite* want = row ? PictureFor(*row, kCardStyle) : nullptr;
    const bool none = !row || !row->app || row->app->screenshots.empty();
    if (want != m_HeroNow && (want || none))
    {
        m_HeroWas = m_HeroFade >= 0.5f ? m_HeroNow : m_HeroWas;
        m_HeroNow = want;
        m_HeroFade = 0;
    }
    Ease(m_HeroFade, 1.0f, deltaMs, 0.004f);
    SetPicture(m_Heroes[0], m_HeroWas);
    SetShown(m_Heroes[0]->GetOwner(), m_HeroWas && m_HeroFade < 1.0f);
    SetPicture(m_Heroes[1], m_HeroNow);
    SetShown(m_Heroes[1]->GetOwner(), m_HeroNow != nullptr);
    const uint8_t alpha = static_cast<uint8_t>(255.0f * m_HeroFade);
    if (m_Heroes[1]->tintColor.a != alpha)
    {
        m_Heroes[1]->SetTint(Deki::Color(255, 255, 255, alpha));
    }
}

void StoreApp::ShowTiles(float deltaMs)
{
    // Under the keyboard while it is up: none.
    const int count = m_KeysShown > 0.0f ? 0 : static_cast<int>(m_Rows.size());
    const float maxScroll = std::max(0.0f, TilesWidth() - kTilesW);
    m_TileScroll = std::clamp(m_TileScroll, 0.0f, maxScroll);
    if (m_Dragging)
    {
        m_TileScrollShown = m_TileScroll;  // a finger moves it at once
    }
    else
    {
        Ease(m_TileScrollShown, m_TileScroll, deltaMs);
    }

    int slot = 0;
    bool ring = false;
    for (int i = 0; i < count && slot < kTileSlots; ++i)
    {
        const bool big = i == m_Selected;
        const float w = big ? kBigW : kTileW;
        const float h = big ? kBigH : kTileH;
        const float x = kTilesX + TileX(i) - m_TileScrollShown;
        const float y = kTilesBottom - h;
        if (x + w < 0 || x > kWidth)
        {
            continue;
        }
        Tile& tile = m_Tiles[slot++];
        if (tile.index < 0)
        {
            tile.root->SetActive(true);
        }
        if (tile.index < 0 || tile.big != big)
        {
            tile.big = big;
            tile.frame->SetSize(w / kPixelsPerMeter, h / kPixelsPerMeter);
            tile.frame->cornerRadius = (big ? 10.0f : 9.0f) / kPixelsPerMeter;
            Place(tile.frame->GetOwner(), w / 2, h / 2);
            Place(tile.picture->GetOwner(), w / 2, h / 2);
            Place(tile.dot->GetOwner(), w - 6, 6);
        }
        tile.index = i;
        Place(tile.root, x, y);
        const Store::AppRow& row = m_Rows[i];
        Deki2D::Sprite* picture = PictureFor(row, big ? kBigTileStyle : kTileStyle);
        SetPicture(tile.picture, picture);
        SetShown(tile.picture->GetOwner(), picture != nullptr);
        SetShown(tile.dot->GetOwner(), row.state == Store::AppState::UpdateAvailable);
        if (big)
        {
            ring = true;
            Place(m_TileRing->GetOwner(), x + w / 2, y + h / 2);
        }
    }
    for (int i = slot; i < kTileSlots; ++i)
    {
        if (m_Tiles[i].index != -1)
        {
            m_Tiles[i].root->SetActive(false);
            m_Tiles[i].index = -1;
        }
    }
    SetShown(m_TileRing->GetOwner(), ring);
}

void StoreApp::ShowHints()
{
    // For buttons only: a finger needs none, and a message or the keyboard
    // takes their place.
    SetShown(m_Hints, !m_UsedPointer && !m_Rows.empty() && !m_Toast->IsActive() && m_KeysShown == 0.0f);
    SetShown(m_TabsHint, m_Search.empty());
    SetShown(m_ClearHint, !m_Search.empty());
}

void StoreApp::ShowName(const std::string& name)
{
    // Up to two lines; a name longer than that is cut where it stops
    // fitting and ends in "...". Fitted once for each name, by its font.
    if (name == m_NameShown)
    {
        return;
    }
    m_NameShown = name;
    m_Name->SetHeight(2 * kNameLineH / kPixelsPerMeter);
    std::string shown = name;
    m_Name->SetText(shown);
    int lines = LinesOf(m_Name);
    while (lines > 2 && !shown.empty())
    {
        // A character shorter each time (all of its UTF-8 bytes), then "...".
        while (!shown.empty() && (static_cast<unsigned char>(shown.back()) & 0xC0) == 0x80)
        {
            shown.pop_back();
        }
        if (!shown.empty())
        {
            shown.pop_back();
        }
        while (!shown.empty() && shown.back() == ' ')
        {
            shown.pop_back();
        }
        m_Name->SetText(shown + "...");
        lines = LinesOf(m_Name);
    }
    m_NameLines = std::clamp(lines, 1, 2);
    m_Name->SetHeight(m_NameLines * kNameLineH / kPixelsPerMeter);
    Place(m_Name->GetOwner(), kMargin + (kInfoW + 8) / 2, kNameY + m_NameLines * kNameLineH / 2);
    // The description below it, to the foot of the picture.
    const float top = kSummaryY + (m_NameLines - 1) * kNameLineH;
    const float height = kCardY + kCardH - top;
    m_Summary->SetHeight(height / kPixelsPerMeter);
    Place(m_Summary->GetOwner(), kMargin + kInfoW / 2, top + height / 2);
}

void StoreApp::ShowSearch(float deltaMs)
{
    Deki2D::TextareaComponent* box = searchBox.Get();
    Deki2D::KeyboardComponent* keys = keyboard.Get();
    if (!box || !keys || !m_Keys)
    {
        return;
    }
    // The box: small at the top right, the whole bar while it is used.
    const bool wide = m_Typing || !m_Search.empty();
    const float w = wide ? kWidth - 2 * kMargin : kSearchSmallW;
    if (box->width != w / kPixelsPerMeter)
    {
        box->width = w / kPixelsPerMeter;
        box->SyncParts();
    }
    Place(box->GetOwner(), kWidth - kMargin - w / 2, kSearchY + kSearchH / 2);

    // The keyboard slides up while typing and down after.
    Ease(m_KeysShown, m_Typing ? 1.0f : 0.0f, deltaMs, 0.002f);
    SetShown(m_Keys, m_KeysShown > 0.0f);
    const float drop = (1.0f - m_KeysShown) * (kHeight - kKeysTop + 16);
    m_Keys->SetLocalPosition(0, -drop / kPixelsPerMeter);
    // Not typing: neither keeps the focus (a tap on OK hands it back to the
    // box after the box said it was done).
    Deki2D::IFocusable* focused = Deki2D::FocusSystem::GetFocused();
    if (!m_Typing && (focused == box || focused == keys))
    {
        Deki2D::FocusSystem::SetFocus(nullptr);
    }
    if (m_FocusKeys)
    {
        // A frame after typing began, so the key that began it is not also
        // the keyboard's. With buttons the keyboard takes them; after a tap
        // the box does, so a real keyboard types into it.
        m_FocusKeys = false;
        if (m_UsedPointer)
        {
            Deki2D::FocusSystem::SetFocus(box);
        }
        else
        {
            Deki2D::FocusSystem::SetFocus(keys);
        }
    }
}

void StoreApp::ShowShelf(float deltaMs)
{
    const int count = static_cast<int>(m_Rows.size());
    m_Selected = std::clamp(m_Selected, 0, std::max(0, count - 1));
    const Store::AppRow* row = count > 0 ? &m_Rows[m_Selected] : nullptr;
    ShowHero(row, deltaMs);
    ShowGlow(m_Glow, row, m_GlowShown);
    ShowTiles(deltaMs);
    SetShown(m_Info, row != nullptr);

    ShowHints();
    if (!row)
    {
        if (!m_Search.empty())
        {
            SetText(m_Empty, "No apps match \"" + OneLine(m_Search, 20) + "\".");
        }
        else if (!m_Model->HasCatalog())
        {
            SetText(m_Empty, m_Model->Refreshing() ? "Getting the store..." : "The store could not be reached.");
        }
        else
        {
            SetText(m_Empty, m_Tab == Tab::Installed ? "Nothing installed yet." : "Nothing here for this device yet.");
        }
        return;
    }
    SetText(m_Empty, "");

    // What it is: the kind, or where it stands on this device.
    const Store::JobStatus job = m_Model->Job();
    if (m_Model->Busy() && job.appId == row->id)
    {
        SetText(m_Kind, job.stage == Store::JobStage::Downloading  ? "DOWNLOADING " + std::to_string(Percent(job)) + "%"
                        : job.stage == Store::JobStage::Checking   ? "CHECKING"
                        : job.stage == Store::JobStage::Installing ? "INSTALLING"
                                                                   : "REMOVING");
        m_Kind->SetColor(kAccentLight);
    }
    else if (row->state == Store::AppState::UpdateAvailable)
    {
        SetText(m_Kind, "UPDATE READY");
        m_Kind->SetColor(kAccentLight);
    }
    else if (row->state == Store::AppState::Installed)
    {
        SetText(m_Kind, "INSTALLED");
        m_Kind->SetColor(kGreen);
    }
    else if (row->state == Store::AppState::Gone)
    {
        SetText(m_Kind, "NOT IN THE STORE");
        m_Kind->SetColor(kRed);
    }
    else
    {
        SetText(m_Kind, row->isGame ? "GAME" : "APP");
        m_Kind->SetColor(kAccentLight);
    }
    ShowName(row->name);
    SetText(m_Summary, OneLine(row->summary, m_NameLines == 1 ? 96 : 70));
}

void StoreApp::ShowPage()
{
    const Store::AppRow row = PageRow();
    if (row.id.empty())
    {
        if (!m_PageId.empty())
        {
            Back();  // the app is gone from the store and from this device
        }
        return;
    }
    ShowGlow(m_PageGlow, &row, m_PageGlowShown);
    SetText(m_PageName, row.name);
    SetText(m_PageDeveloper, row.developer);
    std::string facts = row.isGame ? "Game" : "App";
    if (!row.version.empty())
    {
        facts += "   " + row.version;
    }
    if (row.sizeBytes > 0)
    {
        facts += "   " + SizeText(row.sizeBytes);
    }
    SetText(m_PageFacts, facts);
    const bool verified = row.mark == DekiStore::DeviceMark::Verified;
    const bool tested = row.mark == DekiStore::DeviceMark::Tested;
    const Deki::Color chip = verified ? kGreen : tested ? kAccent : kDim;
    SetText(m_PageChipText, verified                             ? "Verified here"
                            : tested                             ? "Tested here"
                            : row.state == Store::AppState::Gone ? "Not in the store"
                                                                 : "Not tested here");
    m_PageChipText->SetColor(chip);
    m_PageChip->color = Mixed(chip, 0.2f);
    SetText(m_PageSummary, row.summary);
    Deki2D::Sprite* picture = PictureFor(row, kPageStyle);
    SetPicture(m_PagePicture, picture);
    m_PagePicture->GetOwner()->SetActive(picture != nullptr);

    // The buttons: what can be done with this app now. Install is white,
    // Update blue, Remove red; a job at work is quiet with its progress.
    const Store::JobStatus job = m_Model->Job();
    const bool working = m_Model->Busy() && job.appId == row.id;
    std::string labels[2];
    Deki::Color backs[2] = { kLight, Mixed(kRed, 0.25f) };
    Deki::Color inks[2] = { kInk, kRed };
    if (working)
    {
        labels[0] = job.stage == Store::JobStage::Checking     ? "Checking"
                    : job.stage == Store::JobStage::Installing ? "Installing"
                    : job.stage == Store::JobStage::Removing   ? "Removing"
                    : job.total > 0                            ? "Stop   " + std::to_string(Percent(job)) + "%"
                                                               : "Stop";
        backs[0] = kButton;
        inks[0] = kSoft;
    }
    else if (row.state == Store::AppState::Available)
    {
        labels[0] = "Install";
    }
    else if (row.state == Store::AppState::UpdateAvailable)
    {
        labels[0] = "Update";
        backs[0] = kAccent;
        inks[0] = kText;
        labels[1] = m_ConfirmRemove ? "Remove it?" : "Remove";
    }
    else
    {
        labels[0] = m_ConfirmRemove ? "Remove it?" : "Remove";
        backs[0] = backs[1];
        inks[0] = inks[1];
    }
    for (int i = 0; i < 2; ++i)
    {
        if (m_ConfirmRemove && labels[i] == "Remove it?")
        {
            backs[i] = kRed;
            inks[i] = kText;
        }
    }

    // One button the whole width, or two side by side.
    const bool two = !labels[1].empty();
    const float full = kWidth - 2 * kMargin;
    const float half = (full - 8) / 2;
    for (int i = 0; i < 2; ++i)
    {
        Button& b = m_Buttons[i];
        const bool shown = !labels[i].empty();
        SetShown(b.root, shown);
        if (!shown)
        {
            continue;
        }
        Resize(b, two ? kMargin + i * (half + 8) : kMargin, two ? half : full);
        SetText(b.label, labels[i]);
        b.back->color = backs[i];
        b.label->SetColor(inks[i]);
        // With buttons and two to pick from, a ring shows the one picked.
        SetShown(b.ring->GetOwner(), two && !m_UsedPointer && i == m_PageButton);

        const bool downloading = working && i == 0 && job.stage == Store::JobStage::Downloading && job.total > 0;
        SetShown(b.fill->GetOwner(), downloading);
        if (downloading)
        {
            const float done = std::max(b.h, b.w * static_cast<float>(job.received) / job.total);
            b.fill->color = Mixed(kAccent, 0.55f);
            b.fill->SetSize(done / kPixelsPerMeter, b.h / kPixelsPerMeter);
            Place(b.fill->GetOwner(), b.x + done / 2, b.y + b.h / 2);
        }
    }
    if (!two)
    {
        m_PageButton = 0;
    }
}

void StoreApp::ShowToast(float deltaMs)
{
    // A job's progress stays; a message shows for a few seconds.
    const Store::JobStatus job = m_Model->Job();
    std::string text;
    bool progress = false;
    if (m_Model->Busy())
    {
        Store::AppRow row;
        const std::string name = m_Model->Row(job.appId, row) ? row.name : job.appId;
        switch (job.stage)
        {
            case Store::JobStage::Downloading:
                text = "Downloading " + name;
                progress = job.total > 0;
                break;
            case Store::JobStage::Checking: text = "Checking " + name; break;
            case Store::JobStage::Installing: text = "Installing " + name; break;
            case Store::JobStage::Removing: text = "Removing " + name; break;
            default: break;
        }
    }
    else
    {
        text = m_Model->Message();
    }

    text = OneLine(text, 52);
    if (text != m_ToastShown)
    {
        m_ToastShown = text;
        m_ToastMs = 0;
    }
    m_ToastMs += deltaMs;
    const bool shown = !text.empty() && (m_Model->Busy() || m_ToastMs < kToastMs);
    SetShown(m_Toast, shown);
    if (!shown)
    {
        return;
    }
    SetText(m_ToastText, text);
    // Along the foot of the shelf, or above a page's buttons.
    const float y = m_PageId.empty() ? kToastY : 176.0f;
    Place(m_ToastBack->GetOwner(), kWidth / 2, y + kToastH / 2);
    Place(m_ToastText->GetOwner(), kWidth / 2, y + kToastH / 2);
    SetShown(m_ToastBar->GetOwner(), progress);
    if (progress)
    {
        const float full = kWidth - 2 * kMargin - 22;
        const float done = std::max(1.0f, full * static_cast<float>(job.received) / job.total);
        m_ToastBar->SetSize(done / kPixelsPerMeter, 2 / kPixelsPerMeter);
        Place(m_ToastBar->GetOwner(), kMargin + 11 + done / 2, y + kToastH - 3);
    }
}

void StoreApp::Update()
{
    if (!m_Model)
    {
        return;
    }
    const float deltaMs = Deki::Time::GetDeltaTimeF();
    ++m_Frame;
    m_Model->Update();
    Repeat(deltaMs);
    m_Rows = VisibleRows();

    // The page slides in from the right over the shelf, which drifts left a
    // little; going back is the same the other way.
    Ease(m_Slide, m_PageId.empty() ? 0.0f : 1.0f, deltaMs, 0.002f);
    const bool shelfOn = m_Slide < 1.0f;
    const bool pageOn = m_Slide > 0.0f;
    if (shelfOn != m_ShelfOn)
    {
        m_ShelfOn = shelfOn;
        m_Shelf->SetActive(shelfOn);
    }
    if (pageOn != m_PageOn)
    {
        m_PageOn = pageOn;
        m_Page->SetActive(pageOn);
    }
    if (!pageOn)
    {
        m_PageShown.clear();
    }
    m_Shelf->SetLocalPosition(-m_Slide * 0.3f * kWidth / kPixelsPerMeter, 0);
    m_Page->SetLocalPosition((1.0f - m_Slide) * kWidth / kPixelsPerMeter, 0);
    ShowToast(deltaMs);
    if (shelfOn)
    {
        ShowSearch(deltaMs);
        ShowHeader(deltaMs);
        ShowShelf(deltaMs);
    }
    if (pageOn)
    {
        ShowPage();
    }
}

// ---------------------------------------------------------------- doing

void StoreApp::StartTyping()
{
    Deki2D::TextareaComponent* box = searchBox.Get();
    Deki2D::KeyboardComponent* keys = keyboard.Get();
    if (!box || !keys || m_Typing)
    {
        return;
    }
    m_Typing = true;
    box->isEnabled = true;
    keys->isEnabled = true;
    keys->mode = Deki2D::KeyboardMode::Lower;
    m_FocusKeys = true;
}

void StoreApp::StopTyping()
{
    // What was typed stays: the shelf shows what it found, until B or the
    // search box empties it.
    Deki2D::TextareaComponent* box = searchBox.Get();
    Deki2D::KeyboardComponent* keys = keyboard.Get();
    if (!m_Typing)
    {
        return;
    }
    m_Typing = false;
    m_FocusKeys = false;
    m_StoppedFrame = m_Frame;
    Deki2D::FocusSystem::SetFocus(nullptr);
    if (box)
    {
        box->isEnabled = false;
    }
    if (keys)
    {
        keys->isEnabled = false;
    }
}

void StoreApp::ClearSearch()
{
    StopTyping();
    if (Deki2D::TextareaComponent* box = searchBox.Get())
    {
        box->SetText("");
    }
    m_Search.clear();
    m_Selected = 0;
    m_TileScroll = 0;
    m_TileScrollShown = 0;
}

void StoreApp::SelectTab(Tab tab)
{
    if (tab != m_Tab)
    {
        m_Tab = tab;
        m_Selected = 0;
        m_TileScroll = 0;
        m_TileScrollShown = 0;
    }
}

void StoreApp::Select(int index)
{
    const int count = static_cast<int>(m_Rows.size());
    if (count == 0)
    {
        return;
    }
    m_Selected = std::clamp(index, 0, count - 1);
    // Keep it on the screen, with a little of the ones beside it.
    const float left = TileX(m_Selected) - (m_Selected > 0 ? kTilePeek : 0.0f);
    const float right = TileX(m_Selected) + kBigW + (m_Selected < count - 1 ? kTilePeek : 0.0f);
    if (left < m_TileScroll)
    {
        m_TileScroll = left;
    }
    else if (right > m_TileScroll + kTilesW)
    {
        m_TileScroll = right - kTilesW;
    }
}

void StoreApp::Open(int index)
{
    if (index < 0 || index >= static_cast<int>(m_Rows.size()))
    {
        return;
    }
    StopTyping();
    m_Selected = index;
    m_PageId = m_Rows[index].id;
    m_PageShown = m_PageId;
    m_PageButton = 0;
    m_ConfirmRemove = false;
}

void StoreApp::Back()
{
    m_PageId.clear();
    m_ConfirmRemove = false;
}

void StoreApp::Press(int button)
{
    const Store::AppRow row = PageRow();
    if (row.id.empty() || m_PageId.empty())
    {
        return;
    }
    const Store::JobStatus job = m_Model->Job();
    if (m_Model->Busy())
    {
        if (job.appId == row.id && button == 0 && job.stage == Store::JobStage::Downloading)
        {
            m_Model->Cancel();
        }
        return;
    }
    const bool removes =
        (button == 1 && row.state == Store::AppState::UpdateAvailable) ||
        (button == 0 && (row.state == Store::AppState::Installed || row.state == Store::AppState::Gone));
    if (removes)
    {
        // Removing asks once more: the same button again.
        if (!m_ConfirmRemove || m_PageButton != button)
        {
            m_ConfirmRemove = true;
            m_PageButton = button;
            return;
        }
        m_ConfirmRemove = false;
        m_Model->Remove(row.id);
        return;
    }
    m_ConfirmRemove = false;
    if (button == 0 && (row.state == Store::AppState::Available || row.state == Store::AppState::UpdateAvailable))
    {
        m_Model->Install(row.id);
    }
}

void StoreApp::OnKey(uint32_t key)
{
    // On the handheld: A is Enter, B Esc, X Space, Y Tab, Select Backspace,
    // L1 Q and R1 E.
    namespace Keys = DekiInput::Keys;
    m_UsedPointer = false;
    if (!m_PageId.empty())
    {
        if (key == Keys::Esc || key == Keys::Backspace)
        {
            Back();
        }
        else if (key == Keys::Left || key == Keys::Right)
        {
            const bool two = m_Buttons[1].root->IsActive();
            m_PageButton = two ? (key == Keys::Left ? 0 : 1) : 0;
            m_ConfirmRemove = false;
        }
        else if (key == Keys::Enter || key == Keys::Space)
        {
            Press(m_PageButton);
        }
        return;
    }
    // While typing the keys are the keyboard's, but B puts it away; so is
    // the key that ended the typing (OK pressed with A).
    if (m_Typing)
    {
        if (key == Keys::Esc)
        {
            StopTyping();
        }
        return;
    }
    if (m_StoppedFrame == m_Frame)
    {
        return;
    }
    if (key == Keys::Tab)
    {
        StartTyping();
    }
    else if (key == Keys::Esc)
    {
        ClearSearch();
    }
    else if (key == Keys::Left)
    {
        Select(m_Selected - 1);
    }
    else if (key == Keys::Right)
    {
        Select(m_Selected + 1);
    }
    else if (key == Keys::Q)
    {
        SelectTab(static_cast<Tab>((static_cast<int>(m_Tab) + 3) % 4));
    }
    else if (key == Keys::E)
    {
        SelectTab(static_cast<Tab>((static_cast<int>(m_Tab) + 1) % 4));
    }
    else if (key == Keys::Enter || key == Keys::Space)
    {
        Open(m_Selected);
    }
    else if (key == Keys::Backspace)
    {
        m_Model->StartRefresh();
    }
}

void StoreApp::Repeat(float deltaMs)
{
    // Left and right held: again after a moment, then steadily (the
    // handheld's driver sends one press for a held button).
    if (m_HeldKey == 0 || !m_PageId.empty())
    {
        return;
    }
    const float before = m_HeldMs;
    m_HeldMs += deltaMs;
    constexpr float kFirst = 350.0f;
    constexpr float kEvery = 110.0f;
    if (m_HeldMs >= kFirst)
    {
        const int was = before < kFirst ? -1 : static_cast<int>((before - kFirst) / kEvery);
        const int now = static_cast<int>((m_HeldMs - kFirst) / kEvery);
        for (int i = was; i < now; ++i)
        {
            OnKey(m_HeldKey);
        }
    }
}

void StoreApp::OnTap(float x, float y)
{
    const auto inside = [x, y](const Button& b) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; };
    if (!m_PageId.empty())
    {
        if (y < 30 && x < 100)
        {
            Back();
            return;
        }
        for (int i = 0; i < 2; ++i)
        {
            if (m_Buttons[i].root->IsActive() && inside(m_Buttons[i]))
            {
                Press(i);
            }
        }
        return;
    }
    const bool searching = m_Typing || !m_Search.empty();
    if (y < kBarY + 6)
    {
        // The search box, small at the right or the whole bar; else a tab.
        const float boxX = kWidth - kMargin - (searching ? kWidth - 2 * kMargin : kSearchSmallW);
        if (x >= boxX)
        {
            StartTyping();
            return;
        }
        for (int tab = 0; tab < 4; ++tab)
        {
            if (x >= kTabX[tab] - 5 && x < kTabX[tab] + kTabW[tab] + 5)
            {
                SelectTab(static_cast<Tab>(tab));
            }
        }
        return;
    }
    if (m_Typing && y >= kKeysTop)
    {
        return;  // the keyboard's own
    }
    if (m_Rows.empty())
    {
        return;
    }
    if (y >= kCardY && y < kCardY + kCardH)
    {
        Open(m_Selected);  // the picked app's name or picture
    }
    else if (m_Typing)
    {
        return;
    }
    else if (y >= kTilesBottom - kBigH - 4 && y < kTilesBottom + 4)
    {
        // The picked one opens; another is picked.
        const int index = TileAt(x - kTilesX + m_TileScrollShown);
        if (index == m_Selected)
        {
            Open(index);
        }
        else if (index >= 0)
        {
            Select(index);
        }
    }
}

void StoreApp::OnInput(const DekiInput::InputEvent& event)
{
    using Type = DekiInput::InputEventType;
    namespace Keys = DekiInput::Keys;
    if (event.type == Type::KeyDown)
    {
        if (event.key == Keys::Left || event.key == Keys::Right)
        {
            m_HeldKey = event.key;
            m_HeldMs = 0;
        }
        OnKey(event.key);
        return;
    }
    if (event.type == Type::KeyUp)
    {
        if (event.key == m_HeldKey)
        {
            m_HeldKey = 0;
        }
        return;
    }

    // A finger or the mouse, from screen pixels to the 320 x 240 layout.
    const Deki::Engine& engine = Deki::Engine::GetInstance();
    const float scale = engine.GetScreenHeight() > 0 ? kHeight / static_cast<float>(engine.GetScreenHeight()) : 1.0f;
    const float x = event.x * scale;
    const float y = event.y * scale;
    if (event.type == Type::MouseButtonDown || event.type == Type::TouchDown)
    {
        m_UsedPointer = true;
        m_Pressed = true;
        m_Dragging = false;
        m_PressX = x;
        m_PressY = y;
        m_PressScroll = m_TileScroll;
    }
    else if ((event.type == Type::MouseMove || event.type == Type::TouchMove) && m_Pressed)
    {
        // The row of pictures scrolls sideways under a finger.
        if (!m_Dragging && std::fabs(x - m_PressX) > 6.0f && m_PageId.empty() && m_PressY >= kTilesBottom - kBigH - 4)
        {
            m_Dragging = true;
        }
        if (m_Dragging)
        {
            m_TileScroll = m_PressScroll - (x - m_PressX);
        }
    }
    else if ((event.type == Type::MouseButtonUp || event.type == Type::TouchUp) && m_Pressed)
    {
        m_Pressed = false;
        if (!m_Dragging)
        {
            OnTap(x, y);
        }
        m_Dragging = false;
    }
}
