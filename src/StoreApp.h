#pragma once

#include <deki/Engine.h>
#include <deki/reflection/ObjectRef.h>

#include "GradientComponent.h"
#include "IDekiInput.h"
#include "KeyboardComponent.h"
#include "ShapeComponent.h"
#include "SpriteComponent.h"
#include "TextComponent.h"
#include "TextareaComponent.h"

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
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextComponent> heroText;

    // The search: a text box in the scene, and the keyboard on the screen
    // that types into it. In the scene so the editor makes their parts.
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::TextareaComponent> searchBox;
    DEKI_EXPORT
    Deki::ObjectRef<Deki2D::KeyboardComponent> keyboard;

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

    // One picture in the row along the foot of the shelf. There are only as
    // many as fit on the screen; as the row scrolls they show other apps.
    struct Tile
    {
        Deki::Object* root = nullptr;
        Deki2D::ShapeComponent* frame = nullptr;  // behind the picture while it loads
        Deki2D::SpriteComponent* picture = nullptr;
        Deki2D::ShapeComponent* dot = nullptr;  // an update is waiting
        int index = -1;
        bool big = false;
    };

    // A button's name on the handheld, and what it does: "A  Get".
    struct Hint
    {
        Deki2D::ShapeComponent* key = nullptr;
        Deki2D::TextComponent* letter = nullptr;
        Deki2D::TextComponent* label = nullptr;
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
    Button MakeButton(Deki::Object* parent, float x, float y, float w, float h, int order);
    Hint MakeHint(Deki::Object* parent, const char* letter, float w, int order);
    void Place(Deki::Object* object, float x, float y);
    static void Resize(Button& button, float x, float w);
    void BuildHeader();
    void BuildShelf();
    void BuildPage();
    void BuildSearch();
    void UseFont(Deki2D::TextComponent* text, Deki2D::TextComponent* size) const;

    // Showing what is.
    void ShowHeader(float deltaMs);
    void ShowShelf(float deltaMs);
    void ShowHero(const Store::AppRow* row, float deltaMs);
    /// A picture's frame: pulsing softly while the picture is on its way.
    void ShowWaiting(Deki2D::ShapeComponent* frame, bool waiting) const;
    float m_PulseMs = 0;  // where the pulse is, in its cycle
    uint32_t m_Fps = 0;   // the frame rate asked for, lower while something downloads
    void ShowName(const std::string& name);
    void ShowTiles(float deltaMs);
    void ShowHints();
    void ShowSearch(float deltaMs);
    void ShowPage();
    void ShowToast(float deltaMs);
    void ShowGlow(Deki2D::GradientComponent* glow, const Store::AppRow* row, uint8_t shown[3]);
    static void SetText(Deki2D::TextComponent* text, const std::string& value);
    static void SetPicture(Deki2D::SpriteComponent* picture, Deki2D::Sprite* sprite);
    static void SetShown(Deki::Object* object, bool shown);

    // Where each picture sits in the row, from its start.
    float TileX(int index) const;
    float TilesWidth() const;
    int TileAt(float x) const;

    // What the person does.
    void OnInput(const DekiInput::InputEvent& event);
    void OnKey(uint32_t key);
    void OnTap(float x, float y);
    void Repeat(float deltaMs);
    void SelectTab(Tab tab);
    void Select(int index);
    void Open(int index);
    void Back();
    /// Closes the store, unless an install or a removal is under way.
    void Leave();
    void Press(int button);
    void StartTyping();
    void StopTyping();
    void ClearSearch();

    std::vector<Store::AppRow> VisibleRows() const;
    Store::AppRow PageRow() const;
    Deki2D::Sprite* PictureFor(const Store::AppRow& row, const Store::PictureStyle& style,
                               Store::PictureNeed need = Store::PictureNeed::Shown);
    // The pictures the store's parts still hold, which the cache keeps.
    std::vector<const Deki2D::Sprite*> HeldPictures() const;

    std::unique_ptr<Store::DekiHttpNet> m_Net;
    std::unique_ptr<Store::IStoreInstaller> m_Installer;
    std::unique_ptr<Store::StoreModel> m_Model;
    std::unique_ptr<Store::PictureCache> m_Pictures;
    size_t m_InputCallback = 0;
    bool m_Listening = false;

    Deki::Object* m_Root = nullptr;
    Deki::Object* m_Shelf = nullptr;
    Deki::Object* m_Page = nullptr;
    Deki2D::TextComponent* m_TabTexts[4] = {};
    Deki2D::ShapeComponent* m_TabBar = nullptr;  // under the tab picked
    Deki2D::TextComponent* m_Empty = nullptr;
    Deki2D::GradientComponent* m_Glow = nullptr;  // the shelf's background, lit in the picked app's colour
    uint8_t m_GlowShown[3] = {};

    // The app picked, its picture as a card beside its name. A new picture
    // fades in over the one before.
    Deki2D::SpriteComponent* m_Heroes[2] = {};  // the one before, the one now
    Deki2D::Sprite* m_HeroWas = nullptr;
    Deki2D::Sprite* m_HeroNow = nullptr;
    float m_HeroFade = 1;                           // 0 the one before, 1 the one now
    Deki2D::ShapeComponent* m_CardFrame = nullptr;  // under the card, pulsing while its picture comes
    Deki::Object* m_Info = nullptr;
    Deki2D::TextComponent* m_Kind = nullptr;
    Deki2D::TextComponent* m_Name = nullptr;
    Deki2D::TextComponent* m_Summary = nullptr;
    std::string m_NameShown;  // the app name the name text was fitted for
    int m_NameLines = 1;      // the lines it takes, one or two
    int32_t m_NameSize = 0;   // its font size when it fits; a longer name is shown smaller

    std::vector<Tile> m_Tiles;
    Deki2D::ShapeComponent* m_TileRing = nullptr;
    float m_TileScroll = 0;       // where the row is going, in pixels
    float m_TileScrollShown = 0;  // where it is, easing there

    Deki::Object* m_Hints = nullptr;  // the buttons' names along the foot
    Deki::Object* m_TabsHint = nullptr;
    Deki::Object* m_ClearHint = nullptr;
    Deki::Object* m_LeaveHint = nullptr;
    Deki::Object* m_Close = nullptr;  // the button at the top right that closes the store

    // The search. Its box sits small at the top right; while typing or
    // showing what was found it takes the whole top bar, and the keyboard
    // slides up over the foot of the shelf.
    std::string m_Search;  // what the shelf is narrowed to, or empty
    bool m_Typing = false;
    bool m_FocusKeys = false;  // give the keyboard the focus next frame
    float m_KeysShown = 0;     // 0 the keyboard is down, 1 up, easing between
    Deki::Object* m_Keys = nullptr;
    Deki2D::ShapeComponent* m_KeysBack = nullptr;
    uint32_t m_Frame = 0;
    uint32_t m_StoppedFrame = 0;  // keys in the frame typing stopped are the keyboard's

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

    std::vector<Store::AppRow> m_Rows;  // this frame's, for the tab picked or the search
    Tab m_Tab = Tab::All;
    int m_Selected = 0;
    float m_BarX = -1;        // where the tab's bar is, easing to the tab picked
    std::string m_PageId;     // the app whose page is open, or empty for the shelf
    std::string m_PageShown;  // the app the page shows, kept while it slides away
    float m_Slide = 0;        // 0 the shelf, 1 the page, easing between
    bool m_ShelfOn = true;
    bool m_PageOn = true;
    int m_PageButton = 0;
    bool m_ConfirmRemove = false;
    bool m_UsedPointer = false;  // the last thing used was a finger or a mouse, not buttons
    bool m_HasButtons = false;   // the device has a handheld's buttons, whose names the foot shows

    // A finger or a mouse on the screen.
    bool m_Pressed = false;
    bool m_Dragging = false;
    float m_PressX = 0;
    float m_PressY = 0;
    float m_PressScroll = 0;

    // A d-pad direction held down, for repeat: left and right on the shelf.
    uint32_t m_HeldKey = 0;
    float m_HeldMs = 0;
};
