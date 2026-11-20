#include "StoreApp.h"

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
constexpr float kSide = 12.0f;    // the shelf's sides

constexpr float kTabsY = 8.0f;
constexpr float kTabX[4] = { 10.0f, 44.0f, 102.0f, 154.0f };
constexpr float kTabW[4] = { 34.0f, 58.0f, 52.0f, 72.0f };
constexpr float kListTop = 34.0f;
constexpr float kListBottom = kHeight;
constexpr float kRowHeight = 58.0f;
constexpr float kListPad = 4.0f;  // above the first app
constexpr float kBannerWidth = kWidth - 2 * kSide;
constexpr float kBannerHeight = 104.0f;
constexpr float kBannerStep = kBannerHeight + 12.0f;
constexpr float kFadeTop = 30.0f;    // where the banner's fade starts, from its top
constexpr float kBottomRoom = 6.0f;  // under the last app
constexpr int kRowSlots = 5;         // what fits in the list, and one coming in

constexpr int kPictureWidth = 64;
constexpr int kPictureHeight = 48;
constexpr float kRowTextX = kSide + kPictureWidth + 10;
constexpr float kRowTextW = 150.0f;
constexpr float kActionW = 64.0f;
constexpr float kActionH = 20.0f;
constexpr int kPagePictureWidth = 136;
constexpr int kPagePictureHeight = 102;

constexpr float kToastY = 212.0f;
constexpr float kToastMs = 4000.0f;  // how long a message stays

const Deki::Color kTop(20, 25, 43);
const Deki::Color kBottom(9, 10, 16);
const Deki::Color kText(242, 244, 250);
const Deki::Color kDim(136, 145, 168);
const Deki::Color kFaint(96, 104, 128);
const Deki::Color kAccent(92, 142, 255);
const Deki::Color kGreen(76, 205, 140);
const Deki::Color kOrange(255, 172, 66);
const Deki::Color kRed(240, 96, 96);
const Deki::Color kWait(28, 33, 50);
const Deki::Color kShade(10, 12, 20);  // what the banner fades to under its name
const Deki::Color kToast(38, 45, 72);

const char* const kTabNames[4] = { "All", "Games", "Apps", "Installed" };

// The device this build is for. A computer build is an RG40XX H.
#ifndef DEKI_STORE_DEVICE
#define DEKI_STORE_DEVICE "anbernic-rg40xxh"
#endif

// Each group's own place on the screen, in pixels: its children are laid out
// from there, wherever the group moves.
std::map<const Deki::Object*, std::pair<float, float>> g_Origins;

// `color` a little over the background, as a solid colour: a tinted pill or
// a highlight, without drawing anything see-through.
Deki::Color Mixed(const Deki::Color& color, float amount)
{
    const Deki::Color under(16, 20, 34);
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
    return text.substr(0, cut) + "...";
}

// The device's name for the corner of the shelf: the model alone when the
// whole name is long ("RG40XX H" for "Anbernic RG40XX H").
std::string ShortName(const std::string& name)
{
    const size_t space = name.find(' ');
    return name.size() > 14 && space != std::string::npos ? name.substr(space + 1) : name;
}

// A fade one pixel wide and `height` tall, from see-through at the top to
// `color` at the bottom, easing in fast so text over the bottom half reads.
// Stretched across whatever it darkens.
Deki2D::Sprite* MakeFadeSprite(int height, const Deki::Color& color)
{
    Deki2D::Sprite* sprite = Deki2D::Sprite::CreateSolidRGBA(1, height, color.r, color.g, color.b, 0);
    if (!sprite)
    {
        return nullptr;
    }
    for (int y = 0; y < height; ++y)
    {
        const float t = static_cast<float>(y) / static_cast<float>(height - 1);
        sprite->data[y * 3 + 2] = static_cast<uint8_t>(242.0f * std::pow(t, 0.55f));  // RGB565 then alpha
    }
    return sprite;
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
    delete m_FadeSprite;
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

void StoreApp::MakeBackground(Deki::Object* parent, int order)
{
    // The whole screen, in a soft gradient from the top down.
    Deki::Object* object = MakeGroup("Background", parent, kWidth / 2, kHeight / 2);
    auto* gradient = object->AddComponent<Deki2D::GradientComponent>();
    gradient->SetArea(kWidth / kPixelsPerMeter, kHeight / kPixelsPerMeter);
    gradient->SetSimpleGradient(kTop.r, kTop.g, kTop.b, kBottom.r, kBottom.g, kBottom.b);
    gradient->SetLinearGradient(1.5707964f);
    gradient->SetDithering(Deki2D::GradientDitherMode::None);
    gradient->SetSortingOrder(order);
}

StoreApp::Action StoreApp::MakeAction(Deki::Object* parent, float x, float y, int order)
{
    Action action;
    action.back = MakeShape(parent, x, y, kActionW, kActionH, Mixed(kAccent, 0.22f), kActionH / 2, order);
    action.text =
        MakeText(parent, bodyText.Get(), x, y, kActionW, kActionH, kAccent, Deki2D::TextAlign::Center, order + 1);
    return action;
}

StoreApp::Button StoreApp::MakeButton(Deki::Object* parent, float x, float y, float w, float h)
{
    Button button;
    button.root = MakeGroup("Button", parent, kWidth / 2, kHeight / 2);
    button.back = MakeShape(button.root, x, y, w, h, kAccent, h / 2, 61);
    button.fill = MakeShape(button.root, x, y, w, h, kAccent, h / 2, 62);
    button.label = MakeText(button.root, bodyText.Get(), x, y, w, h, kText, Deki2D::TextAlign::Center, 63);
    button.x = x;
    button.y = y;
    button.w = w;
    button.h = h;
    return button;
}

void StoreApp::BuildHeader()
{
    // One line: the tabs on the left, the device on the right.
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i] =
            MakeText(m_Shelf, bodyText.Get(), kTabX[i], kTabsY, kTabW[i], 20, kDim, Deki2D::TextAlign::Center, 22);
        m_TabTexts[i]->SetText(kTabNames[i]);
    }
    m_TabMark = MakeShape(m_Shelf, 0, kTabsY + 20, 16, 2, kAccent, 1, 22);
    const float deviceX = kTabX[3] + kTabW[3] + 4;
    m_Device = MakeText(m_Shelf, smallText.Get(), deviceX, kTabsY, kWidth - 10 - deviceX, 20, kFaint,
                        Deki2D::TextAlign::Right, 22);
}

void StoreApp::BuildShelf()
{
    // The list, cut to the space under the tabs as it scrolls.
    const float listCenter = (kListTop + kListBottom) / 2;
    m_List = MakeGroup("List", m_Shelf, kWidth / 2, listCenter);
    auto* clip = m_List->AddComponent<Deki2D::ClipComponent>();
    clip->width = kWidth / kPixelsPerMeter;
    clip->height = (kListBottom - kListTop) / kPixelsPerMeter;

    m_Highlight = MakeShape(m_List, 6, kListTop, kWidth - 12, kRowHeight, Deki::Color(26, 31, 50), 10, -5);

    // The banner: a wide picture cut to a band, fading dark at its foot under
    // the app's name.
    const float top = kListTop;
    m_Banner.root = MakeGroup("Banner", m_List, kWidth / 2, top);
    Deki::Object* window = MakeGroup("BannerPicture", m_Banner.root, kWidth / 2, top + kBannerHeight / 2);
    auto* cut = window->AddComponent<Deki2D::ClipComponent>();
    cut->width = kBannerWidth / kPixelsPerMeter;
    cut->height = kBannerHeight / kPixelsPerMeter;
    cut->sortingOrder = 2;
    m_Banner.frame = MakeShape(m_Banner.root, kSide, top, kBannerWidth, kBannerHeight, kWait, 4, 1);
    m_Banner.picture = MakePicture(window, kWidth / 2, top + kBannerHeight / 2, 2);
    const float fadeHeight = kBannerHeight - kFadeTop;
    m_FadeSprite = MakeFadeSprite(static_cast<int>(fadeHeight), kShade);
    m_Banner.fade = MakePicture(m_Banner.root, kWidth / 2, top + kFadeTop + fadeHeight / 2, 3);
    m_Banner.fade->sprite = m_FadeSprite;
    m_Banner.fade->GetOwner()->SetScale(kBannerWidth, 1.0f);
    m_Banner.label =
        MakeText(m_Banner.root, smallText.Get(), kSide + 12, top + 58, 160, 12, kAccent, Deki2D::TextAlign::Left, 4);
    m_Banner.label->SetText("FEATURED");
    m_Banner.name =
        MakeText(m_Banner.root, largeText.Get(), kSide + 12, top + 71, 200, 24, kText, Deki2D::TextAlign::Left, 4);
    m_Banner.action = MakeAction(m_Banner.root, kSide + kBannerWidth - 10 - kActionW, top + 74, 4);
    m_Banner.ring = MakeShape(m_Banner.root, kSide - 3, top - 3, kBannerWidth + 6, kBannerHeight + 6, kAccent, 6, 6);
    m_Banner.ring->lineWidth = 2.0f / kPixelsPerMeter;
    m_Banner.root->SetActive(false);

    // The rows, laid out as the first under the tabs; each moves as a whole.
    m_RowSlots.resize(kRowSlots);
    for (Row& row : m_RowSlots)
    {
        row.root = MakeGroup("Row", m_List, kWidth / 2, top);
        const float py = top + (kRowHeight - kPictureHeight) / 2;
        row.frame = MakeShape(row.root, kSide, py, kPictureWidth, kPictureHeight, kWait, 4, 1);
        row.picture = MakePicture(row.root, kSide + kPictureWidth / 2.0f, py + kPictureHeight / 2.0f, 2);
        row.name =
            MakeText(row.root, titleText.Get(), kRowTextX, top + 10, kRowTextW, 18, kText, Deki2D::TextAlign::Left, 2);
        row.sub =
            MakeText(row.root, smallText.Get(), kRowTextX, top + 29, kRowTextW, 14, kDim, Deki2D::TextAlign::Left, 2);
        row.action = MakeAction(row.root, kWidth - kSide - kActionW, top + (kRowHeight - kActionH) / 2, 1);
        row.progress = MakeShape(row.root, kRowTextX, top + kRowHeight - 6, 1, 2, kAccent, 1, 2);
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
    MakeBackground(m_Page, 50);
    MakeText(m_Page, bodyText.Get(), kMargin, 6, 120, 20, kAccent, Deki2D::TextAlign::Left, 54)->SetText("< Store");
    m_PageFrame = MakeShape(m_Page, kMargin, 32, kPagePictureWidth, kPagePictureHeight, kWait, 8, 53);
    m_PagePicture = MakePicture(m_Page, kMargin + kPagePictureWidth / 2.0f, 32 + kPagePictureHeight / 2.0f, 54);
    const float x = kMargin + kPagePictureWidth + 12;
    const float w = kWidth - kMargin - x;
    m_PageName = MakeText(m_Page, largeText.Get(), x, 30, w, 26, kText, Deki2D::TextAlign::Left, 54);
    m_PageDeveloper = MakeText(m_Page, smallText.Get(), x, 56, w, 14, kAccent, Deki2D::TextAlign::Left, 54);
    m_PageFacts = MakeText(m_Page, smallText.Get(), x, 70, w, 14, kDim, Deki2D::TextAlign::Left, 54);
    m_PageChip = MakeShape(m_Page, x, 90, 84, 18, Mixed(kGreen, 0.2f), 9, 53);
    m_PageChipText = MakeText(m_Page, smallText.Get(), x, 90, 84, 18, kGreen, Deki2D::TextAlign::Center, 54);
    m_PageSummary =
        MakeText(m_Page, bodyText.Get(), kMargin, 144, kWidth - 2 * kMargin, 40, kDim, Deki2D::TextAlign::Left, 54);
    m_PageSummary->SetVerticalAlign(Deki2D::TextVerticalAlign::Top);
    m_Buttons[0] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26);
    m_Buttons[1] = MakeButton(m_Page, kMargin, 204, kWidth - 2 * kMargin, 26);
}

void StoreApp::Start()
{
    if (!smallText.Get() || !bodyText.Get() || !titleText.Get() || !largeText.Get())
    {
        DEKI_LOG_ERROR("StoreApp: set smallText, bodyText, titleText and largeText "
                       "to the scene's hidden texts");
        return;
    }
    for (Deki2D::TextComponent* size : { smallText.Get(), bodyText.Get(), titleText.Get(), largeText.Get() })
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

    // The screens, on a soft gradient.
    m_Root = MakeGroup("Store", GetOwner(), kWidth / 2, kHeight / 2);
    MakeBackground(m_Root, -10);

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

bool StoreApp::HasBanner() const
{
    return m_Tab == Tab::All && !m_Rows.empty();
}

float StoreApp::ItemTop(int index) const
{
    if (!HasBanner())
    {
        return kListPad + index * kRowHeight;
    }
    return kListPad + (index == 0 ? 0.0f : kBannerStep + (index - 1) * kRowHeight);
}

float StoreApp::ItemHeight(int index) const
{
    return HasBanner() && index == 0 ? kBannerHeight : kRowHeight;
}

float StoreApp::ContentHeight() const
{
    const int count = static_cast<int>(m_Rows.size());
    return count == 0 ? 0.0f : ItemTop(count - 1) + ItemHeight(count - 1);
}

int StoreApp::ItemAt(float y) const
{
    // `y` is from the top of the list's content.
    for (int i = 0; i < static_cast<int>(m_Rows.size()); ++i)
    {
        if (y >= ItemTop(i) && y < ItemTop(i) + ItemHeight(i))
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

Deki2D::Sprite* StoreApp::PictureFor(const Store::AppRow& row, int width, int height)
{
    if (!row.app || row.app->screenshots.empty())
    {
        return nullptr;
    }
    return m_Pictures->Get(row.app->screenshots.front(), width, height);
}

void StoreApp::ShowHeader(float deltaMs)
{
    SetText(m_Device, m_Model->Refreshing() ? "Updating..." : ShortName(m_Model->Device().name));
    const int tab = static_cast<int>(m_Tab);
    const float target = kTabX[tab] + kTabW[tab] / 2;
    if (m_TabMarkX < 0)
    {
        m_TabMarkX = target;
    }
    Ease(m_TabMarkX, target, deltaMs);
    Place(m_TabMark->GetOwner(), m_TabMarkX, kTabsY + 21);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i]->SetColor(i == static_cast<int>(m_Tab) ? kText : kDim);
    }
}

void StoreApp::ShowAction(Action& action, const Store::AppRow& r)
{
    const Store::JobStatus job = m_Model->Job();
    const bool working = m_Model->Busy() && job.appId == r.id;
    std::string text;
    Deki::Color color = kAccent;
    bool pill = true;
    if (working)
    {
        text = job.stage == Store::JobStage::Downloading ? std::to_string(Percent(job)) + "%" : "...";
        color = kDim;
    }
    else if (r.state == Store::AppState::Available)
    {
        text = "Get";
    }
    else if (r.state == Store::AppState::UpdateAvailable)
    {
        text = "Update";
        color = kOrange;
    }
    else if (r.state == Store::AppState::Installed)
    {
        text = "Installed";
        color = kGreen;
    }
    else
    {
        text = "Remove";
        color = kRed;
    }
    SetText(action.text, text);
    action.text->SetColor(color);
    action.back->GetOwner()->SetActive(pill);
    action.back->color = Mixed(color, 0.22f);
}

void StoreApp::ShowBanner(const Store::AppRow& row, float top, bool picked)
{
    Place(m_Banner.root, kWidth / 2, kListTop + top);
    SetText(m_Banner.name, row.name);
    ShowAction(m_Banner.action, row);
    m_Banner.ring->GetOwner()->SetActive(picked);
    const int width = static_cast<int>(kBannerWidth);
    Deki2D::Sprite* picture = PictureFor(row, width, 4 * width);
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

    // The highlight is for buttons; a finger needs none. The banner has a ring
    // of its own instead.
    const bool onBanner = HasBanner() && m_Selected == 0;
    m_Highlight->GetOwner()->SetActive(count > 0 && !m_UsedPointer && !onBanner);
    const float highlightTarget = ItemTop(m_Selected) - m_ScrollShown;
    if (m_HighlightY < -500)
    {
        m_HighlightY = highlightTarget;
    }
    Ease(m_HighlightY, highlightTarget, deltaMs);
    Place(m_Highlight->GetOwner(), kWidth / 2, kListTop + m_HighlightY + kRowHeight / 2);

    // The banner, when this tab has one.
    const bool banner = HasBanner() && ItemTop(0) + kBannerHeight > m_ScrollShown;
    if (banner != m_Banner.shown)
    {
        m_Banner.root->SetActive(banner);
        m_Banner.shown = banner;
    }
    if (banner)
    {
        ShowBanner(m_Rows[0], ItemTop(0) - m_ScrollShown, onBanner && !m_UsedPointer);
    }

    // The rows: the first that shows, and the ones after it.
    int first = HasBanner() ? 1 : 0;
    while (first < count && ItemTop(first) + kRowHeight <= m_ScrollShown)
    {
        ++first;
    }
    const Store::JobStatus job = m_Model->Job();
    for (int i = 0; i < kRowSlots; ++i)
    {
        Row& slot = m_RowSlots[i];
        const int index = first + i;
        const bool shown = index < count && ItemTop(index) - m_ScrollShown < listHeight;
        if (!shown)
        {
            if (slot.index != -1)
            {
                slot.root->SetActive(false);
                slot.index = -1;
            }
            continue;
        }
        if (slot.index < 0)
        {
            slot.root->SetActive(true);
        }
        slot.index = index;
        const Store::AppRow& r = m_Rows[index];
        Place(slot.root, kWidth / 2, kListTop + ItemTop(index) - m_ScrollShown);

        SetText(slot.name, r.name);
        SetText(slot.sub, r.state == Store::AppState::Gone ? "Not in the store" : OneLine(r.summary, 27));
        ShowAction(slot.action, r);

        const bool downloading =
            m_Model->Busy() && job.appId == r.id && job.stage == Store::JobStage::Downloading && job.total > 0;
        slot.progress->GetOwner()->SetActive(downloading);
        if (downloading)
        {
            const float done = std::max(1.0f, kRowTextW * static_cast<float>(job.received) / job.total);
            slot.progress->SetSize(done / kPixelsPerMeter, 2 / kPixelsPerMeter);
            Place(slot.progress->GetOwner(), kRowTextX + done / 2, kListTop + kRowHeight - 5);
        }

        Deki2D::Sprite* picture = PictureFor(r, kPictureWidth, kPictureHeight);
        SetPicture(slot.picture, picture);
        slot.picture->GetOwner()->SetActive(picture != nullptr);
    }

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
    Deki2D::Sprite* picture = PictureFor(row, kPagePictureWidth, kPagePictureHeight);
    SetPicture(m_PagePicture, picture);
    m_PagePicture->GetOwner()->SetActive(picture != nullptr);

    // The buttons: what can be done with this app now.
    const Store::JobStatus job = m_Model->Job();
    const bool working = m_Model->Busy() && job.appId == row.id;
    std::string labels[2];
    Deki::Color colors[2] = { kAccent, kRed };
    if (working)
    {
        labels[0] = job.stage == Store::JobStage::Checking     ? "Checking"
                    : job.stage == Store::JobStage::Installing ? "Installing"
                    : job.stage == Store::JobStage::Removing   ? "Removing"
                    : job.total > 0                            ? "Stop   " + std::to_string(Percent(job)) + "%"
                                                               : "Stop";
    }
    else if (row.state == Store::AppState::Available)
    {
        labels[0] = "Install";
    }
    else if (row.state == Store::AppState::UpdateAvailable)
    {
        labels[0] = "Update";
        colors[0] = kOrange;
        labels[1] = m_ConfirmRemove ? "Remove it?" : "Remove";
    }
    else
    {
        labels[0] = m_ConfirmRemove ? "Remove it?" : "Remove";
        colors[0] = kRed;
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
        b.x = two ? kMargin + i * (half + 8) : kMargin;
        b.w = two ? half : full;
        Place(b.back->GetOwner(), b.x + b.w / 2, b.y + b.h / 2);
        Place(b.label->GetOwner(), b.x + b.w / 2, b.y + b.h / 2);
        b.back->SetSize(b.w / kPixelsPerMeter, b.h / kPixelsPerMeter);
        b.label->SetWidth(b.w / kPixelsPerMeter);
        SetText(b.label, labels[i]);

        // The first is filled; a second, and one at work, is tinted. With
        // buttons, the one picked is the bright one.
        const bool picked = i == m_PageButton || m_UsedPointer;
        const bool filled = !working && (i == 0 ? picked : (picked && !m_UsedPointer));
        b.back->color = filled ? colors[i] : Mixed(colors[i], 0.22f);
        b.label->SetColor(filled ? kText : colors[i]);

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
    // Keep it on the screen.
    const float top = ItemTop(m_Selected);
    const float bottom = top + ItemHeight(m_Selected);
    const float listHeight = kListBottom - kListTop - kBottomRoom;
    if (top - kListPad < m_Scroll)
    {
        m_Scroll = top - kListPad;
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
        if (y < 28 && x < 120)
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
    if (y >= kTabsY - 4 && y < kListTop - 2)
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
        Open(ItemAt(y - kListTop + m_ScrollShown));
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
