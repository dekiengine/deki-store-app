#pragma once

#include <deki/Engine.h>
#include <deki/reflection/ObjectRef.h>

#include "GradientComponent.h"
#include "IDekiInput.h"
#include "ShapeComponent.h"
#include "SpriteComponent.h"
#include "TextComponent.h"

#include "store/AnbernicInstall.h"
#include "store/DekiHttpNet.h"
#include "store/PictureCache.h"
#include "store/StoreModel.h"

#include <memory>
#include <string>
#include <vector>

DEKI_CATEGORY("App")
DEKI_DESCRIPTION("The Deki Store: find apps for this device, install them, update them and remove them. Works with a "
                 "touch screen, a mouse and buttons.")
class StoreApp : public Deki::Component
{
public:
    // Hidden texts in the scene, one for each size and weight the store writes
    // in. The editor bakes the font at their sizes; every text the store makes
    // takes its font from one of them.
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> smallText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> labelText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> bodyText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> titleText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> largeText;

    ~StoreApp() override;

    void Start() override;
    void Update() override;

private:
    enum class Tab : int
    {
        All,
        Games,
        Apps,
        Installed,
    };

    // A rounded button sized to its label: Get, Update, Installed, a percent.
    struct Action
    {
        Deki2D::ShapeComponent* back = nullptr;
        Deki2D::TextComponent* text = nullptr;
        float right = 0;  // its right edge, which stays put as its label changes
        float y = 0;
        float width = 0;
    };

    // One row of the shelf. There are only as many as fit on the screen; as
    // the shelf scrolls they show other apps.
    struct Row
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* frame = nullptr;  // behind the picture while it loads
        Deki2D::SpriteComponent* picture = nullptr;
        Deki2D::TextComponent* name = nullptr;
        Deki2D::TextComponent* sub = nullptr;
        Action action;
        Deki2D::ShapeComponent* line = nullptr;      // the hairline under it
        Deki2D::ShapeComponent* progress = nullptr;  // under it while it downloads
        int index = -1;
    };

    // The app at the top of All, shown large.
    struct Banner
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* frame = nullptr;
        Deki2D::SpriteComponent* picture = nullptr;
        Deki2D::TextComponent* label = nullptr;
        Deki2D::TextComponent* name = nullptr;
        Deki2D::TextComponent* summary = nullptr;
        Action action;
        Deki2D::ShapeComponent* ring = nullptr;  // around it when picked with buttons
        bool shown = false;
    };

    // A heading over a part of the list: Games, Apps.
    struct Heading
    {
        Deki::Object* root = nullptr;
        Deki2D::TextComponent* text = nullptr;
    };

    // What the list shows, top to bottom: the banner, headings and rows.
    struct Item
    {
        int row = -1;      // the app, in m_Rows, or -1 for a heading
        int heading = -1;  // 0 Games, 1 Apps
        float top = 0;     // from the top of the list's content
        float height = 0;
        bool last = false;  // the last row before a heading or the end
    };

    struct Button
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* back = nullptr;
        Deki2D::ShapeComponent* fill = nullptr;  // progress, under the label
        Deki2D::ShapeComponent* ring = nullptr;  // around it when picked with buttons
        Deki2D::TextComponent* label = nullptr;
        float x = 0;
        float y = 0;
        float w = 0;
        float h = 0;
    };

    // Making the screens. Positions are screen pixels from the top left of
    // the 320 x 240 layout; a parent made with MakeGroup keeps its own place
    // in screen pixels, which its children's are taken from.
    Deki::Object* MakeObject(const char* name, Deki::Object* parent);
    Deki::Object* MakeGroup(const char* name, Deki::Object* parent, float x, float y);
    Deki2D::ShapeComponent* MakeShape(Deki::Object* parent, float x, float y, float w, float h,
                                      const Deki::Color& color, float radius, int order);
    Deki2D::ShapeComponent* MakeRing(Deki::Object* parent, float x, float y, float w, float h, const Deki::Color& color,
                                     float radius, float line, int order);
    Deki2D::TextComponent* MakeText(Deki::Object* parent, Deki2D::TextComponent* size, float x, float y, float w,
                                    float h, const Deki::Color& color, Deki2D::TextAlign align, int order);
    Deki2D::SpriteComponent* MakePicture(Deki::Object* parent, float x, float y, int order);
    Deki2D::GradientComponent* MakeGlow(Deki::Object* parent, int order);
    static void SetGlowColour(Deki2D::GradientComponent* glow, const uint8_t rgb[3]);
    Action MakeAction(Deki::Object* parent, float right, float y, int order);
    Button MakeButton(Deki::Object* parent, float x, float y, float w, float h);
    void Place(Deki::Object* object, float x, float y);
    void BuildHeader();
    void BuildShelf();
    void BuildPage();

    // Showing what is.
    void Layout();
    void ShowHeader(float deltaMs);
    void ShowShelf(float deltaMs);
    void ShowBanner(const Store::AppRow& row, float top, bool picked);
    void ShowAction(Action& action, const Store::AppRow& row);
    void ShowPage();
    void ShowToast(float deltaMs);
    void ShowGlow(Deki2D::GradientComponent* glow, const Store::AppRow* row, uint8_t shown[3]);
    static void SetText(Deki2D::TextComponent* text, const std::string& value);
    static void SetPicture(Deki2D::SpriteComponent* picture, Deki2D::Sprite* sprite);

    // Where each app sits in the list.
    const Item* ItemOf(int row) const;
    float ContentHeight() const;
    int RowAt(float y) const;

    // What the person does.
    void OnInput(const DekiInput::InputEvent& event);
    void OnKey(uint32_t key);
    void OnTap(float x, float y);
    void Repeat(float deltaMs);
    void SelectTab(Tab tab);
    void Select(int index);
    void Open(int index);
    void Back();
    void Press(int button);

    std::vector<Store::AppRow> VisibleRows() const;
    Store::AppRow PageRow() const;
    Deki2D::Sprite* PictureFor(const Store::AppRow& row, const Store::PictureStyle& style);

    std::unique_ptr<Store::DekiHttpNet> m_Net;
    std::unique_ptr<Store::AnbernicInstall> m_Installer;
    std::unique_ptr<Store::StoreModel> m_Model;
    std::unique_ptr<Store::PictureCache> m_Pictures;
    size_t m_InputCallback = 0;
    bool m_Listening = false;

    Deki::Object* m_Root = nullptr;
    Deki::Object* m_Shelf = nullptr;
    Deki::Object* m_List = nullptr;  // clips the rows to the space under the tabs
    Deki::Object* m_Page = nullptr;
    Deki2D::GradientComponent* m_Glow = nullptr;  // the shelf's background, lit in the banner's colour
    uint8_t m_GlowShown[3] = {};
    Deki2D::TextComponent* m_Device = nullptr;
    Deki2D::TextComponent* m_TabTexts[4] = {};
    Deki2D::ShapeComponent* m_TabPill = nullptr;  // behind the tab picked
    Deki2D::ShapeComponent* m_Highlight = nullptr;
    Deki2D::TextComponent* m_Empty = nullptr;
    Banner m_Banner;
    Heading m_Headings[2];
    std::vector<Row> m_RowSlots;
    std::vector<Item> m_Items;

    Deki2D::GradientComponent* m_PageGlow = nullptr;
    uint8_t m_PageGlowShown[3] = {};
    Deki2D::ShapeComponent* m_PageFrame = nullptr;
    Deki2D::SpriteComponent* m_PagePicture = nullptr;
    Deki2D::TextComponent* m_PageName = nullptr;
    Deki2D::TextComponent* m_PageDeveloper = nullptr;
    Deki2D::TextComponent* m_PageFacts = nullptr;
    Deki2D::ShapeComponent* m_PageChip = nullptr;
    Deki2D::TextComponent* m_PageChipText = nullptr;
    Deki2D::TextComponent* m_PageSummary = nullptr;
    Button m_Buttons[2];

    Deki::Object* m_Toast = nullptr;
    Deki2D::ShapeComponent* m_ToastBack = nullptr;
    Deki2D::TextComponent* m_ToastText = nullptr;
    Deki2D::ShapeComponent* m_ToastBar = nullptr;
    std::string m_ToastShown;  // the message the toast shows
    float m_ToastMs = 0;       // how long it has shown it

    std::vector<Store::AppRow> m_Rows;  // this frame's, for the tab picked
    Tab m_Tab = Tab::All;
    int m_Selected = 0;
    float m_Scroll = 0;          // where the shelf is going, in pixels
    float m_ScrollShown = 0;     // where it is, easing there
    float m_HighlightY = -1000;  // where the highlight is, easing to the row picked (-1000: not yet)
    float m_PillX = -1;          // where the tab's pill is, easing to the tab picked
    float m_PillW = 0;
    std::string m_PageId;     // the app whose page is open, or empty for the shelf
    std::string m_PageShown;  // the app the page shows, kept while it slides away
    float m_Slide = 0;        // 0 the shelf, 1 the page, easing between
    bool m_ShelfOn = true;
    bool m_PageOn = true;
    int m_PageButton = 0;
    bool m_ConfirmRemove = false;
    bool m_UsedPointer = false;  // the last thing used was a finger or a mouse, not buttons

    // A finger or a mouse on the screen.
    bool m_Pressed = false;
    bool m_Dragging = false;
    float m_PressX = 0;
    float m_PressY = 0;
    float m_PressScroll = 0;

    // A d-pad direction held down, for repeat.
    uint32_t m_HeldKey = 0;
    float m_HeldMs = 0;
};
