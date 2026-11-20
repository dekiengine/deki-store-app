#include "StoreApp.h"

#include "ClipComponent.h"
#include "DekiInput.h"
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
constexpr float kMargin = 14.0f;  // the app page's sides

// The tabs: a segmented control at the top left.
constexpr float kSegX = 10.0f;
constexpr float kSegY = 8.0f;
constexpr float kSegH = 24.0f;
constexpr float kTabX[4] = { 13.0f, 46.0f, 98.0f, 143.0f };
constexpr float kTabW[4] = { 33.0f, 52.0f, 45.0f, 62.0f };
constexpr float kSegW = kTabX[3] + kTabW[3] + 3.0f - kSegX;

// The list under it.
constexpr float kListTop = 38.0f;
constexpr float kListBottom = kHeight;
constexpr float kListPad = 4.0f;  // above the first item
constexpr float kBannerX = 10.0f;
constexpr float kBannerW = kWidth - 2 * kBannerX;
constexpr float kBannerH = 112.0f;
constexpr float kBannerGap = 10.0f;
constexpr float kHeadingH = 26.0f;
constexpr float kRowH = 50.0f;
constexpr float kRowX = 12.0f;
constexpr float kRowRight = kWidth - 12.0f;
constexpr int kRowSlots = 6;  // what fits in the list, and one coming in
constexpr float kBottomRoom = 6.0f;

constexpr int kThumbW = 56;
constexpr int kThumbH = 42;
constexpr float kRowTextX = kRowX + kThumbW + 10;
constexpr float kActionH = 20.0f;

constexpr int kPagePictureW = 136;
constexpr int kPagePictureH = 102;

constexpr float kToastY = 212.0f;
constexpr float kToastMs = 4000.0f;  // how long a message stays

// How the pictures are shown.
const Store::PictureStyle kBannerStyle{ static_cast<int>(kBannerW), static_cast<int>(kBannerH), 14, 36 };
const Store::PictureStyle kThumbStyle{ kThumbW, kThumbH, 9, -1 };
const Store::PictureStyle kPageStyle{ kPagePictureW, kPagePictureH, 12, -1 };

const Deki::Color kBg(9, 10, 15);
const Deki::Color kText(246, 247, 250);
const Deki::Color kSoft(190, 196, 210);
const Deki::Color kDim(128, 136, 156);
const Deki::Color kAccent(82, 140, 255);
const Deki::Color kAccentLight(150, 185, 255);
const Deki::Color kGreen(64, 200, 130);
const Deki::Color kRed(240, 96, 96);
const Deki::Color kControl(24, 27, 38);
const Deki::Color kControlOn(52, 57, 74);
const Deki::Color kButton(40, 45, 60);
const Deki::Color kLight(240, 242, 248);
const Deki::Color kInk(12, 14, 20);
const Deki::Color kLine(26, 29, 40);
const Deki::Color kWait(24, 28, 40);
const Deki::Color kHighlight(22, 25, 35);
const Deki::Color kChipLine(44, 49, 64);
const Deki::Color kToast(38, 45, 72);
const uint8_t kDefaultGlow[3] = { 22, 26, 40 };

const char* const kTabNames[4] = { "All", "Games", "Apps", "Installed" };
const char* const kHeadingNames[2] = { "Games", "Apps" };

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

// The device's name for the corner of the shelf: the model alone when the
// whole name is long ("RG40XX H" for "Anbernic RG40XX H").
std::string ShortName(const std::string& name)
{
    const size_t space = name.find(' ');
    return name.size() > 14 && space != std::string::npos ? name.substr(space + 1) : name;
}

// About how wide a label is in the small bold text, for a button that fits it.
float LabelWidth(const std::string& label)
{
    return 5.6f * static_cast<float>(label.size());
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

StoreApp::Action StoreApp::MakeAction(Deki::Object* parent, float right, float y, int order)
{
    Action action;
    action.right = right;
    action.y = y;
    action.width = 40;
    action.back = MakeShape(parent, right - action.width, y, action.width, kActionH, kLight, kActionH / 2, order);
    action.text = MakeText(parent, labelText.Get(), right - action.width, y, action.width, kActionH, kInk,
                           Deki2D::TextAlign::Center, order + 1);
    return action;
}

StoreApp::Button StoreApp::MakeButton(Deki::Object* parent, float x, float y, float w, float h)
{
    Button button;
    button.root = MakeGroup("Button", parent, kWidth / 2, kHeight / 2);
    button.back = MakeShape(button.root, x, y, w, h, kLight, h / 2, 61);
    button.fill = MakeShape(button.root, x, y, w, h, kAccent, h / 2, 62);
    button.label = MakeText(button.root, labelText.Get(), x, y, w, h, kInk, Deki2D::TextAlign::Center, 63);
    button.ring = MakeRing(button.root, x - 3, y - 3, w + 6, h + 6, kText, h / 2 + 3, 2, 64);
    button.x = x;
    button.y = y;
    button.w = w;
    button.h = h;
    return button;
}

void StoreApp::BuildHeader()
{
    // The tabs, as one rounded control with a pill behind the one picked.
    MakeShape(m_Shelf, kSegX, kSegY, kSegW, kSegH, kControl, kSegH / 2, 20);
    m_TabPill = MakeShape(m_Shelf, kTabX[0], kSegY + 3, kTabW[0], kSegH - 6, kControlOn, (kSegH - 6) / 2, 21);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i] =
            MakeText(m_Shelf, labelText.Get(), kTabX[i], kSegY, kTabW[i], kSegH, kDim, Deki2D::TextAlign::Center, 22);
        m_TabTexts[i]->SetText(kTabNames[i]);
    }

    // The device, in an outlined chip on the right.
    const float chipW = 68.0f;
    const float chipX = kWidth - 10 - chipW;
    MakeRing(m_Shelf, chipX, kSegY + 2, chipW, kSegH - 4, kChipLine, (kSegH - 4) / 2, 1, 20);
    m_Device =
        MakeText(m_Shelf, smallText.Get(), chipX, kSegY + 2, chipW, kSegH - 4, kDim, Deki2D::TextAlign::Center, 22);
}

void StoreApp::BuildShelf()
{
    // The list, cut to the space under the tabs as it scrolls.
    const float top = kListTop;
    m_List = MakeGroup("List", m_Shelf, kWidth / 2, (kListTop + kListBottom) / 2);
    auto* clip = m_List->AddComponent<Deki2D::ClipComponent>();
    clip->width = kWidth / kPixelsPerMeter;
    clip->height = (kListBottom - kListTop) / kPixelsPerMeter;

    m_Highlight = MakeShape(m_List, 6, top, kWidth - 12, kRowH, kHighlight, 12, -5);

    // The banner: the app's picture with rounded corners, fading dark at its
    // foot under the app's name.
    m_Banner.root = MakeGroup("Banner", m_List, kWidth / 2, top);
    m_Banner.frame = MakeShape(m_Banner.root, kBannerX, top, kBannerW, kBannerH, kWait, 14, 1);
    m_Banner.picture = MakePicture(m_Banner.root, kWidth / 2, top + kBannerH / 2, 2);
    m_Banner.label = MakeText(m_Banner.root, labelText.Get(), kBannerX + 14, top + 52, 200, 14, kAccentLight,
                              Deki2D::TextAlign::Left, 4);
    m_Banner.name =
        MakeText(m_Banner.root, largeText.Get(), kBannerX + 14, top + 65, 200, 26, kText, Deki2D::TextAlign::Left, 4);
    m_Banner.summary =
        MakeText(m_Banner.root, smallText.Get(), kBannerX + 14, top + 91, 190, 14, kSoft, Deki2D::TextAlign::Left, 4);
    m_Banner.action = MakeAction(m_Banner.root, kBannerX + kBannerW - 12, top + 82, 4);
    m_Banner.ring = MakeRing(m_Banner.root, kBannerX - 3, top - 3, kBannerW + 6, kBannerH + 6, kText, 17, 2, 6);
    m_Banner.root->SetActive(false);

    // The headings.
    for (int i = 0; i < 2; ++i)
    {
        m_Headings[i].root = MakeGroup("Heading", m_List, kWidth / 2, top);
        m_Headings[i].text =
            MakeText(m_Headings[i].root, titleText.Get(), kRowX, top + 4, 200, 20, kText, Deki2D::TextAlign::Left, 2);
        m_Headings[i].text->SetText(kHeadingNames[i]);
        m_Headings[i].root->SetActive(false);
    }

    // The rows, laid out as the first under the tabs; each moves as a whole.
    m_RowSlots.resize(kRowSlots);
    for (Row& row : m_RowSlots)
    {
        row.root = MakeGroup("Row", m_List, kWidth / 2, top);
        const float py = top + (kRowH - kThumbH) / 2;
        row.frame = MakeShape(row.root, kRowX, py, kThumbW, kThumbH, kWait, 9, 1);
        row.picture = MakePicture(row.root, kRowX + kThumbW / 2.0f, py + kThumbH / 2.0f, 2);
        row.name = MakeText(row.root, bodyText.Get(), kRowTextX, top + 7, 160, 18, kText, Deki2D::TextAlign::Left, 2);
        row.sub = MakeText(row.root, smallText.Get(), kRowTextX, top + 26, 160, 14, kDim, Deki2D::TextAlign::Left, 2);
        row.action = MakeAction(row.root, kRowRight, top + (kRowH - kActionH) / 2, 2);
        row.line = MakeShape(row.root, kRowTextX, top + kRowH - 1, kRowRight - kRowTextX, 1, kLine, 0, 1);
        row.progress = MakeShape(row.root, kRowTextX, top + kRowH - 4, 1, 2, kAccent, 1, 2);
        row.root->SetActive(false);
    }
    m_Empty =
        MakeText(m_List, bodyText.Get(), kMargin, 110, kWidth - 2 * kMargin, 40, kDim, Deki2D::TextAlign::Center, 2);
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
    m_Buttons[0] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26);
    m_Buttons[1] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26);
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
         { smallText.Get(), labelText.Get(), bodyText.Get(), titleText.Get(), largeText.Get() })
    {
        size->GetOwner()->SetActive(false);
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
    m_Glow = MakeGlow(m_Root, -10);
    std::copy(kDefaultGlow, kDefaultGlow + 3, m_GlowShown);
    std::copy(kDefaultGlow, kDefaultGlow + 3, m_PageGlowShown);
    m_Shelf = MakeGroup("Shelf", m_Root, kWidth / 2, kHeight / 2);
    BuildHeader();
    BuildShelf();
    BuildPage();

    m_Toast = MakeGroup("Toast", m_Root, kWidth / 2, kHeight / 2);
    m_ToastBack = MakeShape(m_Toast, kMargin, kToastY, kWidth - 2 * kMargin, 22, kToast, 11, 80);
    m_ToastText = MakeText(m_Toast, smallText.Get(), kMargin + 10, kToastY, kWidth - 2 * kMargin - 20, 22, kText,
                           Deki2D::TextAlign::Center, 81);
    m_ToastBar = MakeShape(m_Toast, kMargin + 11, kToastY + 18, 1, 2, kAccent, 1, 82);
    m_Toast->SetActive(false);

    m_InputCallback =
        DekiInput::DekiInput::RegisterEventCallback([this](const DekiInput::InputEvent& event) { OnInput(event); });
    m_Listening = true;
    m_Model->Start();
}

// ---------------------------------------------------------------- the list

void StoreApp::Layout()
{
    // All: the first app as the banner, then the games and the apps under
    // their headings. The other tabs: their apps, one under the other.
    m_Items.clear();
    float y = kListPad;
    const int count = static_cast<int>(m_Rows.size());
    int first = 0;
    if (m_Tab == Tab::All && count > 0)
    {
        m_Items.push_back({ 0, -1, y, kBannerH, true });
        y += kBannerH + kBannerGap;
        first = 1;
    }
    const auto addRows = [&](int heading, int games)
    {
        bool headed = heading < 0;
        for (int i = first; i < count; ++i)
        {
            if (games >= 0 && m_Rows[i].isGame != (games == 1))
            {
                continue;
            }
            if (!headed)
            {
                m_Items.push_back({ -1, heading, y, kHeadingH, false });
                y += kHeadingH;
                headed = true;
            }
            m_Items.push_back({ i, -1, y, kRowH, false });
            y += kRowH;
        }
    };
    if (m_Tab == Tab::All)
    {
        addRows(0, 1);
        addRows(1, 0);
    }
    else
    {
        addRows(-1, -1);
    }
    for (size_t i = 0; i < m_Items.size(); ++i)
    {
        m_Items[i].last = i + 1 == m_Items.size() || m_Items[i + 1].row < 0;
    }
}

const StoreApp::Item* StoreApp::ItemOf(int row) const
{
    for (const Item& item : m_Items)
    {
        if (item.row == row)
        {
            return &item;
        }
    }
    return nullptr;
}

float StoreApp::ContentHeight() const
{
    return m_Items.empty() ? 0.0f : m_Items.back().top + m_Items.back().height;
}

int StoreApp::RowAt(float y) const
{
    // `y` is from the top of the list's content.
    for (const Item& item : m_Items)
    {
        if (item.row >= 0 && y >= item.top && y < item.top + item.height)
        {
            return item.row;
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

std::vector<Store::AppRow> StoreApp::VisibleRows() const
{
    std::vector<Store::AppRow> rows;
    for (const Store::AppRow& row : m_Model->Rows())
    {
        const bool gone = row.state == Store::AppState::Gone;
        const bool show = m_Tab == Tab::All     ? !gone
                          : m_Tab == Tab::Games ? row.isGame && !gone
                          : m_Tab == Tab::Apps  ? !row.isGame && !gone
                                                : row.state != Store::AppState::Available;
        if (show)
        {
            rows.push_back(row);
        }
    }
    // All: the first stays the banner; the games come before the apps, as
    // their headings do.
    if (m_Tab == Tab::All && rows.size() > 1)
    {
        std::stable_partition(rows.begin() + 1, rows.end(), [](const Store::AppRow& row) { return row.isGame; });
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
    // The background glows faintly in the colour of the app at the top.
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
    SetText(m_Device, m_Model->Refreshing() ? "Updating" : ShortName(m_Model->Device().name));
    const int tab = static_cast<int>(m_Tab);
    if (m_PillX < 0)
    {
        m_PillX = kTabX[tab];
        m_PillW = kTabW[tab];
    }
    const float wasX = m_PillX;
    const float wasW = m_PillW;
    Ease(m_PillX, kTabX[tab], deltaMs);
    Ease(m_PillW, kTabW[tab], deltaMs);
    if (m_PillX != wasX || m_PillW != wasW)
    {
        m_TabPill->SetSize(m_PillW / kPixelsPerMeter, (kSegH - 6) / kPixelsPerMeter);
    }
    Place(m_TabPill->GetOwner(), m_PillX + m_PillW / 2, kSegY + kSegH / 2);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i]->SetColor(i == tab ? kText : kDim);
    }
}

void StoreApp::ShowAction(Action& action, const Store::AppRow& r)
{
    // Get is white, Update blue, the rest quiet.
    const Store::JobStatus job = m_Model->Job();
    const bool working = m_Model->Busy() && job.appId == r.id;
    std::string text;
    Deki::Color back = kButton;
    Deki::Color ink = kSoft;
    if (working)
    {
        text = job.stage == Store::JobStage::Downloading ? std::to_string(Percent(job)) + "%" : "...";
    }
    else if (r.state == Store::AppState::Available)
    {
        text = "Get";
        back = kLight;
        ink = kInk;
    }
    else if (r.state == Store::AppState::UpdateAvailable)
    {
        text = "Update";
        back = kAccent;
        ink = kText;
    }
    else if (r.state == Store::AppState::Installed)
    {
        text = "Installed";
    }
    else
    {
        text = "Remove";
        back = Mixed(kRed, 0.25f);
        ink = kRed;
    }
    SetText(action.text, text);
    action.text->SetColor(ink);
    action.back->color = back;
    const float width = std::max(40.0f, LabelWidth(text) + 22);
    if (width != action.width)
    {
        action.width = width;
        action.back->SetSize(width / kPixelsPerMeter, kActionH / kPixelsPerMeter);
        action.text->SetWidth(width / kPixelsPerMeter);
        Place(action.back->GetOwner(), action.right - width / 2, action.y + kActionH / 2);
        Place(action.text->GetOwner(), action.right - width / 2, action.y + kActionH / 2);
    }
}

void StoreApp::ShowBanner(const Store::AppRow& row, float top, bool picked)
{
    Place(m_Banner.root, kWidth / 2, kListTop + top);
    SetText(m_Banner.label, row.isGame ? "FEATURED GAME" : "FEATURED APP");
    SetText(m_Banner.name, row.name);
    SetText(m_Banner.summary, OneLine(row.summary, 38));
    ShowAction(m_Banner.action, row);
    m_Banner.ring->GetOwner()->SetActive(picked);
    Deki2D::Sprite* picture = PictureFor(row, kBannerStyle);
    SetPicture(m_Banner.picture, picture);
    m_Banner.picture->GetOwner()->SetActive(picture != nullptr);
}

void StoreApp::ShowShelf(float deltaMs)
{
    const int count = static_cast<int>(m_Rows.size());
    m_Selected = std::clamp(m_Selected, 0, std::max(0, count - 1));
    const float listHeight = kListBottom - kListTop;
    const float maxScroll = std::max(0.0f, ContentHeight() + kBottomRoom - listHeight);
    m_Scroll = std::clamp(m_Scroll, 0.0f, maxScroll);
    if (m_Dragging)
    {
        m_ScrollShown = m_Scroll;  // a finger moves it at once
    }
    else
    {
        Ease(m_ScrollShown, m_Scroll, deltaMs);
    }
    const float scroll = m_ScrollShown;
    const auto onScreen = [&](const Item& item)
    { return item.top + item.height > scroll && item.top - scroll < listHeight; };

    // The highlight is for buttons; a finger needs none. The banner has a ring
    // of its own instead.
    const Item* picked = ItemOf(m_Selected);
    const bool onBanner = picked && picked->height == kBannerH;
    m_Highlight->GetOwner()->SetActive(picked && !m_UsedPointer && !onBanner);
    if (picked)
    {
        if (m_HighlightY < -500)
        {
            m_HighlightY = picked->top - scroll;
        }
        Ease(m_HighlightY, picked->top - scroll, deltaMs);
        Place(m_Highlight->GetOwner(), kWidth / 2, kListTop + m_HighlightY + kRowH / 2);
    }

    bool banner = false;
    bool headings[2] = { false, false };
    int slot = 0;
    const Store::JobStatus job = m_Model->Job();
    for (const Item& item : m_Items)
    {
        if (!onScreen(item))
        {
            continue;
        }
        const float top = item.top - scroll;
        if (item.heading >= 0)
        {
            Heading& heading = m_Headings[item.heading];
            headings[item.heading] = true;
            Place(heading.root, kWidth / 2, kListTop + top);
            continue;
        }
        if (item.height == kBannerH)
        {
            banner = true;
            if (!m_Banner.shown)
            {
                m_Banner.root->SetActive(true);
                m_Banner.shown = true;
            }
            ShowBanner(m_Rows[item.row], top, onBanner && !m_UsedPointer);
            continue;
        }
        if (slot >= kRowSlots)
        {
            continue;
        }
        Row& row = m_RowSlots[slot++];
        if (row.index < 0)
        {
            row.root->SetActive(true);
        }
        row.index = item.row;
        const Store::AppRow& r = m_Rows[item.row];
        Place(row.root, kWidth / 2, kListTop + top);
        SetText(row.name, r.name);
        SetText(row.sub, r.state == Store::AppState::Gone ? "Not in the store" : OneLine(r.summary, 30));
        ShowAction(row.action, r);
        row.line->GetOwner()->SetActive(!item.last);

        const bool downloading =
            m_Model->Busy() && job.appId == r.id && job.stage == Store::JobStage::Downloading && job.total > 0;
        row.progress->GetOwner()->SetActive(downloading);
        if (downloading)
        {
            const float full = kRowRight - kRowTextX;
            const float done = std::max(1.0f, full * static_cast<float>(job.received) / job.total);
            row.progress->SetSize(done / kPixelsPerMeter, 2 / kPixelsPerMeter);
            Place(row.progress->GetOwner(), kRowTextX + done / 2, kListTop + kRowH - 3);
        }

        Deki2D::Sprite* picture = PictureFor(r, kThumbStyle);
        SetPicture(row.picture, picture);
        row.picture->GetOwner()->SetActive(picture != nullptr);
    }

    // What is not on the screen this frame, hidden.
    for (int i = slot; i < kRowSlots; ++i)
    {
        if (m_RowSlots[i].index != -1)
        {
            m_RowSlots[i].root->SetActive(false);
            m_RowSlots[i].index = -1;
        }
    }
    if (!banner && m_Banner.shown)
    {
        m_Banner.root->SetActive(false);
        m_Banner.shown = false;
    }
    for (int i = 0; i < 2; ++i)
    {
        if (m_Headings[i].root->IsActive() != headings[i])
        {
            m_Headings[i].root->SetActive(headings[i]);
        }
    }

    ShowGlow(m_Glow, m_Tab == Tab::All && count > 0 ? &m_Rows[0] : nullptr, m_GlowShown);

    if (count > 0)
    {
        SetText(m_Empty, "");
    }
    else if (!m_Model->HasCatalog())
    {
        SetText(m_Empty, m_Model->Refreshing() ? "Getting the store..." : "The store could not be reached.");
    }
    else
    {
        SetText(m_Empty, m_Tab == Tab::Installed ? "Nothing installed yet." : "Nothing here for this device yet.");
    }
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
        if (b.root->IsActive() != shown)
        {
            b.root->SetActive(shown);
        }
        if (!shown)
        {
            continue;
        }
        const float w = two ? half : full;
        const float x = two ? kMargin + i * (half + 8) : kMargin;
        if (w != b.w || x != b.x)
        {
            b.x = x;
            b.w = w;
            Place(b.back->GetOwner(), b.x + b.w / 2, b.y + b.h / 2);
            Place(b.label->GetOwner(), b.x + b.w / 2, b.y + b.h / 2);
            Place(b.ring->GetOwner(), b.x + b.w / 2, b.y + b.h / 2);
            b.back->SetSize(b.w / kPixelsPerMeter, b.h / kPixelsPerMeter);
            b.ring->SetSize((b.w + 6) / kPixelsPerMeter, (b.h + 6) / kPixelsPerMeter);
            b.label->SetWidth(b.w / kPixelsPerMeter);
        }
        SetText(b.label, labels[i]);
        b.back->color = backs[i];
        b.label->SetColor(inks[i]);
        // With buttons and two to pick from, a ring shows the one picked.
        b.ring->GetOwner()->SetActive(two && !m_UsedPointer && i == m_PageButton);

        const bool downloading = working && i == 0 && job.stage == Store::JobStage::Downloading && job.total > 0;
        b.fill->GetOwner()->SetActive(downloading);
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
    if (m_Toast->IsActive() != shown)
    {
        m_Toast->SetActive(shown);
    }
    if (!shown)
    {
        return;
    }
    SetText(m_ToastText, text);
    // Over the bottom of the shelf, or above a page's buttons.
    const float y = m_PageId.empty() ? kToastY : 176.0f;
    Place(m_ToastBack->GetOwner(), kWidth / 2, y + 11);
    Place(m_ToastText->GetOwner(), kWidth / 2, y + 11);
    m_ToastBar->GetOwner()->SetActive(progress);
    if (progress)
    {
        const float full = kWidth - 2 * kMargin - 22;
        const float done = std::max(1.0f, full * static_cast<float>(job.received) / job.total);
        m_ToastBar->SetSize(done / kPixelsPerMeter, 2 / kPixelsPerMeter);
        Place(m_ToastBar->GetOwner(), kMargin + 11 + done / 2, y + 19);
    }
}

void StoreApp::Update()
{
    if (!m_Model)
    {
        return;
    }
    const float deltaMs = Deki::Time::GetDeltaTimeF();
    m_Model->Update();
    Repeat(deltaMs);
    m_Rows = VisibleRows();
    Layout();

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
    if (shelfOn)
    {
        ShowHeader(deltaMs);
        ShowShelf(deltaMs);
    }
    if (pageOn)
    {
        ShowPage();
    }
    ShowToast(deltaMs);
}

// ---------------------------------------------------------------- doing

void StoreApp::SelectTab(Tab tab)
{
    if (tab != m_Tab)
    {
        m_Tab = tab;
        m_Selected = 0;
        m_Scroll = 0;
        m_ScrollShown = 0;
        m_HighlightY = -1000;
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
    const Item* item = ItemOf(m_Selected);
    if (!item)
    {
        return;
    }
    // Keep it on the screen, with its heading when it is the first under one.
    float top = item->top - kListPad;
    if (item != m_Items.data() && (item - 1)->heading >= 0)
    {
        top = (item - 1)->top;
    }
    const float bottom = item->top + item->height;
    const float listHeight = kListBottom - kListTop - kBottomRoom;
    if (top < m_Scroll)
    {
        m_Scroll = std::max(0.0f, top);
    }
    else if (bottom > m_Scroll + listHeight)
    {
        m_Scroll = bottom - listHeight;
    }
}

void StoreApp::Open(int index)
{
    if (index < 0 || index >= static_cast<int>(m_Rows.size()))
    {
        return;
    }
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
    namespace Keys = DekiInput::Keys;
    m_UsedPointer = false;
    const bool onPage = !m_PageId.empty();
    if (key == Keys::Tab)
    {
        m_Model->StartRefresh();
        return;
    }
    if (onPage)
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
    if (key == Keys::Up)
    {
        Select(m_Selected - 1);
    }
    else if (key == Keys::Down)
    {
        Select(m_Selected + 1);
    }
    else if (key == Keys::Left || key == Keys::Q)
    {
        SelectTab(static_cast<Tab>((static_cast<int>(m_Tab) + 3) % 4));
    }
    else if (key == Keys::Right || key == Keys::E)
    {
        SelectTab(static_cast<Tab>((static_cast<int>(m_Tab) + 1) % 4));
    }
    else if (key == Keys::Enter || key == Keys::Space)
    {
        Open(m_Selected);
    }
}

void StoreApp::Repeat(float deltaMs)
{
    // Up and down held: again after a moment, then steadily (the handheld's
    // driver sends one press for a held button).
    if (m_HeldKey == 0 || !m_PageId.empty())
    {
        return;
    }
    const float before = m_HeldMs;
    m_HeldMs += deltaMs;
    constexpr float kFirst = 350.0f;
    constexpr float kEvery = 90.0f;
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
    if (!m_PageId.empty())
    {
        if (y < 30 && x < 100)
        {
            Back();
            return;
        }
        for (int i = 0; i < 2; ++i)
        {
            const Button& b = m_Buttons[i];
            if (b.root->IsActive() && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h)
            {
                Press(i);
            }
        }
        return;
    }
    if (y >= kSegY - 2 && y < kSegY + kSegH + 2)
    {
        for (int tab = 0; tab < 4; ++tab)
        {
            if (x >= kTabX[tab] && x < kTabX[tab] + kTabW[tab])
            {
                SelectTab(static_cast<Tab>(tab));
            }
        }
        return;
    }
    if (y >= kListTop && y < kListBottom)
    {
        Open(RowAt(y - kListTop + m_ScrollShown));
    }
}

void StoreApp::OnInput(const DekiInput::InputEvent& event)
{
    using Type = DekiInput::InputEventType;
    namespace Keys = DekiInput::Keys;
    if (event.type == Type::KeyDown)
    {
        if (event.key == Keys::Up || event.key == Keys::Down)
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
        m_PressScroll = m_Scroll;
    }
    else if ((event.type == Type::MouseMove || event.type == Type::TouchMove) && m_Pressed)
    {
        if (!m_Dragging && std::fabs(y - m_PressY) > 6.0f && m_PageId.empty() && m_PressY >= kListTop)
        {
            m_Dragging = true;
        }
        if (m_Dragging)
        {
            m_Scroll = m_PressScroll - (y - m_PressY);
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
