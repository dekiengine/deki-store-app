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
#include <system_error>

namespace
{
// The screen is laid out at 320 x 240 and drawn larger on a larger screen.
constexpr float kWidth = 320.0f;
constexpr float kHeight = 240.0f;
constexpr float kPixelsPerMeter = 16.0f;

constexpr float kTopBar = 26.0f;
constexpr float kTabsTop = 26.0f;
constexpr float kTabsHeight = 24.0f;
constexpr float kListTop = 54.0f;
constexpr float kStatusHeight = 18.0f;
constexpr float kListBottom = kHeight - kStatusHeight - 2.0f;
constexpr float kCardHeight = 52.0f;
constexpr float kCardStep = 56.0f;
constexpr float kCardWidth = 304.0f;
constexpr int kCardSlots = 5;  // what fits in the list, and one coming in

constexpr int kPictureWidth = 64;
constexpr int kPictureHeight = 48;
constexpr int kPagePictureWidth = 160;
constexpr int kPagePictureHeight = 120;

const Deki::Color kBackground(12, 14, 24);
const Deki::Color kBar(20, 24, 38);
const Deki::Color kCard(28, 33, 50);
const Deki::Color kText(236, 240, 248);
const Deki::Color kDim(138, 147, 168);
const Deki::Color kAccent(61, 126, 255);
const Deki::Color kGreen(63, 185, 122);
const Deki::Color kOrange(240, 160, 48);
const Deki::Color kRed(220, 80, 80);
const Deki::Color kPictureWait(40, 46, 66);

const char* const kTabNames[4] = { "All", "Games", "Apps", "Installed" };

// The store's host, and the device it is, as this build was made for. A
// computer build is an RG40XX H against the store on this computer.
#ifndef DEKI_STORE_DEVICE
#define DEKI_STORE_DEVICE "anbernic-rg40xxh"
#endif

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
}

// ---------------------------------------------------------------- making

void StoreApp::SetTreeActive(Deki::Object* object, bool active)
{
    // Each object of the tree: a hidden parent alone does not hide what is
    // drawn under it.
    object->SetActive(active);
    for (Deki::Object* child : object->GetChildren())
    {
        SetTreeActive(child, active);
    }
}

Deki::Object* StoreApp::MakeObject(const char* name, Deki::Object* parent)
{
    Deki::Object* object = GetOwner()->GetOwnerScene()->CreateDekiObject(name);
    object->SetParent(parent);
    return object;
}

void StoreApp::Place(Deki::Object* object, float x, float y)
{
    // From screen pixels, (0, 0) at the top left, to meters around the
    // camera, y up.
    object->SetLocalPosition((x - kWidth / 2) / kPixelsPerMeter, (kHeight / 2 - y) / kPixelsPerMeter);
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

StoreApp::Button StoreApp::MakeButton(Deki::Object* parent, float x, float y, float w, float h)
{
    Button button;
    button.root = MakeObject("Button", parent);
    button.back = MakeShape(button.root, x, y, w, h, kAccent, h / 2, 31);
    button.fill = MakeShape(button.root, x, y, w, h, kGreen, h / 2, 32);
    button.label = MakeText(button.root, bodyText.Get(), x, y, w, h, kText, Deki2D::TextAlign::Center, 33);
    button.x = x;
    button.y = y;
    button.w = w;
    button.h = h;
    return button;
}

void StoreApp::BuildShelf()
{
    m_Shelf = MakeObject("Shelf", m_Root);
    m_Cards.resize(kCardSlots);
    for (Card& card : m_Cards)
    {
        card.root = MakeObject("Card", m_Shelf);
        card.back = MakeShape(card.root, 8, 0, kCardWidth, kCardHeight, kCard, 6, 1);
        card.ring = MakeShape(card.root, 8, 0, kCardWidth, kCardHeight, kAccent, 6, 2);
        card.ring->lineWidth = 2.0f / kPixelsPerMeter;
        card.noPicture = MakeShape(card.root, 12, 2, kPictureWidth, kPictureHeight, kPictureWait, 4, 3);
        card.picture = MakePicture(card.root, 12 + kPictureWidth / 2.0f, 2 + kPictureHeight / 2.0f, 4);
        card.name = MakeText(card.root, bodyText.Get(), 84, 6, 150, 18, kText, Deki2D::TextAlign::Left, 4);
        card.info = MakeText(card.root, smallText.Get(), 84, 26, 150, 16, kDim, Deki2D::TextAlign::Left, 4);
        card.badge = MakeShape(card.root, 240, 8, 64, 18, kAccent, 9, 3);
        card.badgeText = MakeText(card.root, smallText.Get(), 240, 8, 64, 18, kText, Deki2D::TextAlign::Center, 4);
        card.mark = MakeText(card.root, smallText.Get(), 236, 30, 72, 14, kDim, Deki2D::TextAlign::Center, 4);
    }
    m_Empty = MakeText(m_Shelf, bodyText.Get(), 8, 100, 304, 40, kDim, Deki2D::TextAlign::Center, 4);
}

void StoreApp::BuildPage()
{
    m_Page = MakeObject("Page", m_Root);
    m_PageNoPicture = MakeShape(m_Page, 8, 34, kPagePictureWidth, kPagePictureHeight, kPictureWait, 6, 3);
    m_PagePicture = MakePicture(m_Page, 8 + kPagePictureWidth / 2.0f, 34 + kPagePictureHeight / 2.0f, 4);
    m_PageName = MakeText(m_Page, titleText.Get(), 176, 34, 136, 22, kText, Deki2D::TextAlign::Left, 4);
    m_PageDeveloper = MakeText(m_Page, smallText.Get(), 176, 58, 136, 14, kDim, Deki2D::TextAlign::Left, 4);
    m_PageFacts = MakeText(m_Page, smallText.Get(), 176, 74, 136, 14, kDim, Deki2D::TextAlign::Left, 4);
    m_PageMark = MakeText(m_Page, smallText.Get(), 176, 90, 136, 14, kGreen, Deki2D::TextAlign::Left, 4);
    m_PageSummary = MakeText(m_Page, smallText.Get(), 8, 158, 304, 32, kText, Deki2D::TextAlign::Left, 4);
    m_PageSummary->SetVerticalAlign(Deki2D::TextVerticalAlign::Top);
    m_Buttons[0] = MakeButton(m_Page, 8, 194, 148, 24);
    m_Buttons[1] = MakeButton(m_Page, 164, 194, 148, 24);
}

void StoreApp::Start()
{
    if (!smallText.Get() || !bodyText.Get() || !titleText.Get())
    {
        DEKI_LOG_ERROR("StoreApp: set smallText, bodyText and titleText to the scene's hidden texts");
        return;
    }
    for (Deki2D::TextComponent* size : { smallText.Get(), bodyText.Get(), titleText.Get() })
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
    m_Root = MakeObject("Store", GetOwner());
    MakeShape(m_Root, 0, 0, kWidth, kHeight, kBackground, 0, -10);
    MakeShape(m_Root, 0, 0, kWidth, kTopBar, kBar, 0, 20);
    m_Title = MakeText(m_Root, titleText.Get(), 10, 3, 200, 20, kText, Deki2D::TextAlign::Left, 21);
    m_Refreshing = MakeText(m_Root, smallText.Get(), 200, 5, 112, 16, kDim, Deki2D::TextAlign::Right, 21);
    m_TabsBar = MakeShape(m_Root, 0, kTabsTop, kWidth, kTabsHeight, kBar, 0, 20);
    m_TabPill = MakeShape(m_Root, 8, kTabsTop + 3, 72, 18, kAccent, 9, 21);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i] = MakeText(m_Root, smallText.Get(), 8 + i * 76.0f, kTabsTop + 3, 72, 18, kText,
                                 Deki2D::TextAlign::Center, 22);
        m_TabTexts[i]->SetText(kTabNames[i]);
    }
    MakeShape(m_Root, 0, kHeight - kStatusHeight, kWidth, kStatusHeight, kBar, 0, 20);
    m_Status =
        MakeText(m_Root, smallText.Get(), 8, kHeight - kStatusHeight + 1, 304, 16, kDim, Deki2D::TextAlign::Left, 21);
    BuildShelf();
    BuildPage();

    m_InputCallback =
        DekiInput::DekiInput::RegisterEventCallback([this](const DekiInput::InputEvent& event) { OnInput(event); });
    m_Listening = true;
    m_Model->Start();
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
        const bool installed = row.state != Store::AppState::Available;
        const bool show = m_Tab == Tab::All     ? row.state != Store::AppState::Gone
                          : m_Tab == Tab::Games ? row.isGame && row.state != Store::AppState::Gone
                          : m_Tab == Tab::Apps  ? !row.isGame && row.state != Store::AppState::Gone
                                                : installed;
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
    if (!m_Model->Row(m_PageId, row))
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

void StoreApp::ShowTabs()
{
    Place(m_TabPill->GetOwner(), 8 + static_cast<int>(m_Tab) * 76.0f + 36, kTabsTop + 3 + 9);
    for (int i = 0; i < 4; ++i)
    {
        m_TabTexts[i]->SetColor(i == static_cast<int>(m_Tab) ? kText : kDim);
    }
}

void StoreApp::ShowShelf()
{
    const int count = static_cast<int>(m_Rows.size());
    m_Selected = std::clamp(m_Selected, 0, std::max(0, count - 1));
    const float listHeight = kListBottom - kListTop;
    const float maxScroll = std::max(0.0f, count * kCardStep - 4 - listHeight);
    m_Scroll = std::clamp(m_Scroll, 0.0f, maxScroll);

    const int first = static_cast<int>(m_Scroll / kCardStep);
    for (int i = 0; i < kCardSlots; ++i)
    {
        Card& card = m_Cards[i];
        const int row = first + i;
        if (row >= count)
        {
            if (card.row != -1)
            {
                SetTreeActive(card.root, false);
                card.row = -1;
            }
            continue;
        }
        if (card.row < 0)
        {
            SetTreeActive(card.root, true);
        }
        card.row = row;
        const Store::AppRow& r = m_Rows[row];
        // The card's own shapes are laid out at its top; the card moves.
        card.root->SetLocalPosition(0, -(kListTop + row * kCardStep - m_Scroll) / kPixelsPerMeter);
        card.ring->GetOwner()->SetActive(row == m_Selected && m_Model && !m_Pressed);

        SetText(card.name, r.name);
        std::string info = r.developer.empty() ? std::string() : r.developer + "  ";
        info += r.state == Store::AppState::Gone ? "No longer in the store" : (r.isGame ? "Game" : "App");
        if (r.sizeBytes > 0)
        {
            info += "  " + SizeText(r.sizeBytes);
        }
        SetText(card.info, info);

        const Store::JobStatus job = m_Model->Job();
        const bool working = m_Model->Busy() && job.appId == r.id;
        std::string badge;
        Deki::Color badgeColor = kAccent;
        if (working)
        {
            badge = job.total > 0 ? std::to_string(static_cast<int>(100.0 * job.received / job.total)) + "%" : "...";
            badgeColor = kDim;
        }
        else if (r.state == Store::AppState::Available)
        {
            badge = "Get";
        }
        else if (r.state == Store::AppState::UpdateAvailable)
        {
            badge = "Update";
            badgeColor = kOrange;
        }
        else if (r.state == Store::AppState::Installed)
        {
            badge = "Installed";
            badgeColor = kGreen;
        }
        else
        {
            badge = "Remove";
            badgeColor = kRed;
        }
        SetText(card.badgeText, badge);
        card.badge->color = badgeColor;
        SetText(card.mark, r.mark == DekiStore::DeviceMark::Verified ? "Verified"
                           : r.mark == DekiStore::DeviceMark::Tested ? "Tested"
                                                                     : "");
        card.mark->SetColor(r.mark == DekiStore::DeviceMark::Verified ? kGreen : kAccent);

        Deki2D::Sprite* picture = PictureFor(r, kPictureWidth, kPictureHeight);
        SetPicture(card.picture, picture);
        card.picture->GetOwner()->SetActive(picture != nullptr);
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
        Back();
        return;
    }
    SetText(m_PageName, row.name);
    SetText(m_PageDeveloper, row.developer.empty() ? std::string() : "by " + row.developer);
    std::string facts = row.isGame ? "Game" : "App";
    if (!row.version.empty())
    {
        facts += "  " + row.version;
    }
    if (row.sizeBytes > 0)
    {
        facts += "  " + SizeText(row.sizeBytes);
    }
    SetText(m_PageFacts, facts);
    SetText(m_PageMark, row.mark == DekiStore::DeviceMark::Verified ? "Verified here"
                        : row.mark == DekiStore::DeviceMark::Tested ? "Tested here"
                        : row.state == Store::AppState::Gone        ? "Not in the store"
                                                                    : "Not tested here");
    m_PageMark->SetColor(row.mark == DekiStore::DeviceMark::Verified ? kGreen
                         : row.mark == DekiStore::DeviceMark::Tested ? kAccent
                                                                     : kDim);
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
        const char* doing = job.stage == Store::JobStage::Checking     ? "Checking"
                            : job.stage == Store::JobStage::Installing ? "Installing"
                            : job.stage == Store::JobStage::Removing   ? "Removing"
                                                                       : "Stop";
        labels[0] = doing;
        if (job.stage == Store::JobStage::Downloading && job.total > 0)
        {
            labels[0] += " " + std::to_string(static_cast<int>(100.0 * job.received / job.total)) + "%";
        }
        colors[0] = kDim;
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
    for (int i = 0; i < 2; ++i)
    {
        Button& button = m_Buttons[i];
        const bool shown = !labels[i].empty();
        if (button.root->IsActive() != shown)
        {
            SetTreeActive(button.root, shown);
        }
        if (!shown)
        {
            continue;
        }
        SetText(button.label, labels[i]);
        // The button picked with buttons is filled; the other is a card with
        // its label in the button's colour.
        const bool picked = i == m_PageButton;
        button.back->color = picked ? colors[i] : kCard;
        button.label->SetColor(picked ? kText : colors[i]);
        const bool downloading = working && i == 0 && job.stage == Store::JobStage::Downloading && job.total > 0;
        button.fill->GetOwner()->SetActive(downloading);
        if (downloading)
        {
            const float done = std::max(1.0f, button.w * static_cast<float>(job.received) / job.total);
            button.fill->SetSize(done / kPixelsPerMeter, button.h / kPixelsPerMeter);
            Place(button.fill->GetOwner(), button.x + done / 2, button.y + button.h / 2);
        }
    }
    if (labels[1].empty())
    {
        m_PageButton = 0;
    }
}

void StoreApp::ShowStatus()
{
    const Store::JobStatus job = m_Model->Job();
    std::string status;
    if (m_Model->Busy())
    {
        Store::AppRow row;
        const std::string name = m_Model->Row(job.appId, row) ? row.name : job.appId;
        switch (job.stage)
        {
            case Store::JobStage::Downloading:
                status = "Downloading " + name;
                if (job.total > 0)
                {
                    status += " " + std::to_string(static_cast<int>(100.0 * job.received / job.total)) + "%";
                }
                break;
            case Store::JobStage::Checking: status = "Checking " + name; break;
            case Store::JobStage::Installing: status = "Installing " + name; break;
            case Store::JobStage::Removing: status = "Removing " + name; break;
            default: break;
        }
    }
    else
    {
        status = m_Model->Message();
    }
    // One line: what does not fit ends in "...", cut between characters.
    constexpr size_t kStatusChars = 50;
    if (status.size() > kStatusChars)
    {
        size_t cut = kStatusChars - 3;
        while (cut > 0 && (static_cast<unsigned char>(status[cut]) & 0xC0) == 0x80)
        {
            --cut;
        }
        status = status.substr(0, cut) + "...";
    }
    SetText(m_Status, status);
    SetText(m_Refreshing, m_Model->Refreshing() ? "Updating..." : "");
}

void StoreApp::Update()
{
    if (!m_Model)
    {
        return;
    }
    m_Model->Update();
    Repeat(Deki::Time::GetDeltaTimeF());

    m_Rows = VisibleRows();
    const bool onPage = !m_PageId.empty();
    if (m_ShownPage != static_cast<int>(onPage))
    {
        m_ShownPage = static_cast<int>(onPage);
        SetTreeActive(m_Shelf, !onPage);
        SetTreeActive(m_Page, onPage);
        m_TabPill->GetOwner()->SetActive(!onPage);
        m_TabsBar->GetOwner()->SetActive(!onPage);
        for (auto* tab : m_TabTexts)
        {
            tab->GetOwner()->SetActive(!onPage);
        }
        for (Card& card : m_Cards)
        {
            card.row = -2;  // shown again below, as it is now
        }
    }
    SetText(m_Title, onPage ? "< Deki Store" : "Deki Store");
    if (onPage)
    {
        ShowPage();
    }
    else
    {
        ShowTabs();
        ShowShelf();
    }
    ShowStatus();
}

// ---------------------------------------------------------------- doing

void StoreApp::SelectTab(Tab tab)
{
    if (tab != m_Tab)
    {
        m_Tab = tab;
        m_Selected = 0;
        m_Scroll = 0;
    }
}

void StoreApp::Select(int row)
{
    const int count = static_cast<int>(m_Rows.size());
    if (count == 0)
    {
        return;
    }
    m_Selected = std::clamp(row, 0, count - 1);
    // Keep it on the screen.
    const float top = m_Selected * kCardStep;
    const float listHeight = kListBottom - kListTop;
    if (top < m_Scroll)
    {
        m_Scroll = top;
    }
    else if (top + kCardHeight > m_Scroll + listHeight)
    {
        m_Scroll = top + kCardHeight - listHeight;
    }
}

void StoreApp::Open(int row)
{
    if (row < 0 || row >= static_cast<int>(m_Rows.size()))
    {
        return;
    }
    m_Selected = row;
    m_PageId = m_Rows[row].id;
    m_PageButton = 0;
    m_ConfirmRemove = false;
}

void StoreApp::Back()
{
    m_PageId.clear();
    m_ConfirmRemove = false;
}

void StoreApp::Refresh()
{
    m_Model->StartRefresh();
}

void StoreApp::Press(int button)
{
    const Store::AppRow row = PageRow();
    if (row.id.empty())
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
        if (!m_ConfirmRemove)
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
    const bool onPage = !m_PageId.empty();
    if (key == Keys::Tab)
    {
        Refresh();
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
            m_PageButton = m_Buttons[1].root->IsActiveInHierarchy() ? (key == Keys::Left ? 0 : 1) : 0;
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
        if (y < kTopBar && x < 160)
        {
            Back();
            return;
        }
        for (int i = 0; i < 2; ++i)
        {
            const Button& b = m_Buttons[i];
            if (b.root->IsActiveInHierarchy() && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h)
            {
                if (i != m_PageButton)
                {
                    m_ConfirmRemove = false;
                }
                m_PageButton = i;
                Press(i);
            }
        }
        return;
    }
    if (y >= kTabsTop && y < kTabsTop + kTabsHeight)
    {
        const int tab = static_cast<int>((x - 8) / 76.0f);
        if (x >= 8 && tab >= 0 && tab < 4)
        {
            SelectTab(static_cast<Tab>(tab));
        }
        return;
    }
    if (y >= kListTop && y < kListBottom && x >= 8 && x < 8 + kCardWidth)
    {
        const float inList = y - kListTop + m_Scroll;
        const int row = static_cast<int>(inList / kCardStep);
        if (inList - row * kCardStep < kCardHeight)
        {
            Open(row);
        }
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
