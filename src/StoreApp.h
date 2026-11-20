#pragma once

#include <deki/Engine.h>
#include <deki/reflection/ObjectRef.h>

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
    // Hidden texts in the scene, one at each size the store writes in. The
    // editor bakes the font at their sizes; every text the store makes takes
    // its font from one of them.
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> smallText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> bodyText;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> titleText;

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

    // One card on the shelf. There are only as many as fit on the screen; as
    // the shelf scrolls they show other apps.
    struct Card
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* back = nullptr;
        Deki2D::ShapeComponent* ring = nullptr;  // around the card picked with buttons
        Deki2D::SpriteComponent* picture = nullptr;
        Deki2D::ShapeComponent* noPicture = nullptr;
        Deki2D::TextComponent* name = nullptr;
        Deki2D::TextComponent* info = nullptr;
        Deki2D::ShapeComponent* badge = nullptr;
        Deki2D::TextComponent* badgeText = nullptr;
        Deki2D::TextComponent* mark = nullptr;
        int row = -1;
    };

    struct Button
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* back = nullptr;
        Deki2D::ShapeComponent* fill = nullptr;  // progress, under the label
        Deki2D::TextComponent* label = nullptr;
        float x = 0;
        float y = 0;
        float w = 0;
        float h = 0;
    };

    // Making the screens.
    Deki::Object* MakeObject(const char* name, Deki::Object* parent);
    Deki2D::ShapeComponent* MakeShape(Deki::Object* parent, float x, float y, float w, float h,
                                      const Deki::Color& color, float radius, int order);
    Deki2D::TextComponent* MakeText(Deki::Object* parent, Deki2D::TextComponent* size, float x, float y, float w,
                                    float h, const Deki::Color& color, Deki2D::TextAlign align, int order);
    Deki2D::SpriteComponent* MakePicture(Deki::Object* parent, float x, float y, int order);
    Button MakeButton(Deki::Object* parent, float x, float y, float w, float h);
    void Place(Deki::Object* object, float x, float y);
    static void SetTreeActive(Deki::Object* object, bool active);
    void BuildShelf();
    void BuildPage();

    // Showing what is.
    void ShowTabs();
    void ShowShelf();
    void ShowPage();
    void ShowStatus();
    static void SetText(Deki2D::TextComponent* text, const std::string& value);
    static void SetPicture(Deki2D::SpriteComponent* picture, Deki2D::Sprite* sprite);

    // What the person does.
    void OnInput(const DekiInput::InputEvent& event);
    void OnKey(uint32_t key);
    void OnTap(float x, float y);
    void Repeat(float deltaMs);
    void SelectTab(Tab tab);
    void Select(int row);
    void Open(int row);
    void Back();
    void Press(int button);
    void Refresh();

    std::vector<Store::AppRow> VisibleRows() const;
    Store::AppRow PageRow() const;
    Deki2D::Sprite* PictureFor(const Store::AppRow& row, int width, int height);

    std::unique_ptr<Store::DekiHttpNet> m_Net;
    std::unique_ptr<Store::AnbernicInstall> m_Installer;
    std::unique_ptr<Store::StoreModel> m_Model;
    std::unique_ptr<Store::PictureCache> m_Pictures;
    size_t m_InputCallback = 0;
    bool m_Listening = false;

    Deki::Object* m_Root = nullptr;
    Deki::Object* m_Shelf = nullptr;
    Deki::Object* m_Page = nullptr;
    Deki2D::TextComponent* m_Title = nullptr;
    Deki2D::TextComponent* m_Refreshing = nullptr;
    Deki2D::ShapeComponent* m_TabsBar = nullptr;
    Deki2D::ShapeComponent* m_TabPill = nullptr;
    Deki2D::TextComponent* m_TabTexts[4] = {};
    Deki2D::TextComponent* m_Empty = nullptr;
    Deki2D::TextComponent* m_Status = nullptr;
    std::vector<Card> m_Cards;

    Deki2D::SpriteComponent* m_PagePicture = nullptr;
    Deki2D::ShapeComponent* m_PageNoPicture = nullptr;
    Deki2D::TextComponent* m_PageName = nullptr;
    Deki2D::TextComponent* m_PageDeveloper = nullptr;
    Deki2D::TextComponent* m_PageFacts = nullptr;
    Deki2D::TextComponent* m_PageMark = nullptr;
    Deki2D::TextComponent* m_PageSummary = nullptr;
    Button m_Buttons[2];

    std::vector<Store::AppRow> m_Rows;  // this frame's, for the tab picked
    Tab m_Tab = Tab::All;
    int m_Selected = 0;
    float m_Scroll = 0;    // pixels the shelf is scrolled down
    std::string m_PageId;  // the app whose page is open, or empty for the shelf
    int m_ShownPage = -1;  // what the screen shows: 0 the shelf, 1 a page, -1 nothing yet
    int m_PageButton = 0;
    bool m_ConfirmRemove = false;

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
