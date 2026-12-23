#ifndef GAME_CLIENT_COMPONENTS_ZZ_CLICKGUI_H
#define GAME_CLIENT_COMPONENTS_ZZ_CLICKGUI_H

#include <base/vmath.h>
#include <engine/input.h>
#include <game/client/component.h>
#include "mio_behavior_analysis.h"
#include <array>
#include <functional>
#include <engine/shared/protocol.h>
#include <game/client/zz_mio.h>

using vec2 = vector2_base<float>;

class CUIRect;

class CZZClickGui : public CComponent
{
public:
    int Sizeof() const override { return sizeof(*this); }

    struct SGlowFlyoutLayout
    {
        vec2 Pos;
        vec2 SquarePos;
        float SquareSize;
        vec2 HueBarPos;
        float HueBarW;
    };

    bool IsCapturingInput() const;
    bool CatalogMatches(int Panel, const char *pSearch) const;
    void OpenCatalogSettings(int Panel, int Row);
    void RenderCatalogPage(CUIRect View, int Panel, bool IncludeBots = false);

    void OnConsoleInit() override;
    void OnReset() override;
    void OnRender() override;
    void OnNewSnapshot() override;
    bool OnInput(const IInput::CEvent &Event) override;
    bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
    float m_PickerScale = 1.f;
	bool m_ColorPickerOpen = false;
    int* m_pColorPickerTarget = nullptr;
    vec2 m_ColorPickerPos;
    void RenderColorPickerFlyout(float Alpha);
    void HandleColorPickerMouseDown();

    bool CustomHudUsesGlass();
    void RenderCustomHud(float ScreenW, float ScreenH, float Alpha);
    ColorRGBA HudWidgetColor(int Type, ColorRGBA Fallback);
    void WithHudWidget(int Type, vec2 Origin, const std::function<void()> &Draw);
    void EnterHudEditor();
    void ExitHudEditor(bool Save);

    struct SHudPropWindow {
        bool Open = false;
        int Index = -1;
        vec2 Pos;
    } m_HudPropWindow;


private:
	bool m_RenderingGlassContents = false;
	static constexpr int NUM_PANELS = 8; // 7 + Search
	static constexpr int MAX_PANEL_ROWS = 32;
	static constexpr float PANEL_WIDTH = 160.0f;
	static constexpr float HEADER_HEIGHT = 21.0f;
	static constexpr float BODY_PADDING = 1.0f;
	static constexpr float ROW_GAP = 0.0f;

	static constexpr int MAX_SEARCH_RESULTS = 32;
	static constexpr int MAX_HUD_ELEMENTS = 32;

	float m_Anim = 0.0f;
    int m_PropertiesPanel=-1, m_PropertiesRow=-1;
    bool m_PropertiesOpen=false, m_PropertiesDragging=false;
    float m_PropertiesAnim=0.f, m_PropertiesScroll=0.f;
    vec2 m_PropertiesPos=vec2(0,0), m_PropertiesDragOffset=vec2(0,0);
    void RenderModuleProperties(float Alpha);
    bool HandleModulePropertiesClick();
    float m_HudEditorAnim=0.f, m_HudCatalogScroll=0.f;
    bool m_HudEditorClosing=false;
    char m_aLoadedHudEnabled[33]{};
	float m_UiScale = 1.0f;
	bool m_WasOpen = false;
	bool m_PositionsInitialized = false;

	bool m_aCollapsed[NUM_PANELS];
	int m_aZOrder[NUM_PANELS];
	float m_aCollapseAnim[NUM_PANELS];
	float m_aPanelHoverAnim[NUM_PANELS];

	float m_aaRowHoverAnim[NUM_PANELS][MAX_PANEL_ROWS];
	float m_aaToggleAnim[NUM_PANELS][MAX_PANEL_ROWS];
	float m_aaSliderAnim[NUM_PANELS][MAX_PANEL_ROWS];

	vec2 m_aPanelPos[NUM_PANELS];
    float m_aPanelScroll[NUM_PANELS]{}, m_aPanelScrollTarget[NUM_PANELS]{};
    int m_DragScrollPanel = -1, m_RenderingPanel = -1;
	vec2 m_aPanelRenderPos[NUM_PANELS];

	vec2 m_MousePos;
	bool m_DraggingPanel = false;
	int m_DragPanel = -1;
	vec2 m_DragOffset;

	int FindKeyForBind(const char *pBindCmd) const;
	int m_DragSliderPanel = -1;
	int m_DragSliderRow = -1;
	float m_ScaleDragStartNativeX = 0.0f;
	int m_ScaleDragStartVal = 100;
	float m_ScaleDragStartTrackW = 100.0f;
	bool m_WaitingForBind = false;
	bool m_FlyoutConsumedClick = false;
	char m_aFlyoutBindCmd[64] = {0};

	float m_ThemePulse = 0.0f;
	int m_LastTheme = -1;
	SZZThemePalette m_RenderPalette;

	// Better Tips — global hover flag (classic style), set during RenderPanel, used after the panel loop
	bool m_AnyRowHovered = false;

	bool m_WeaponGlowExpanded = false;
	float m_WeaponGlowExpandAnim = 0.0f;
	vec2 m_WeaponGlowRowPos;
	bool m_DraggingSV = false;
	bool m_DraggingHue = false;
	float m_PickerHue = 0, m_PickerSaturation = 1, m_PickerValue = 1;
	int *m_pPickerLastTarget = nullptr;
	int m_PickerLastPacked = -1;
	void SetPickerHsv(float Hue, float Saturation, float Value);
	char m_aLoadedHudLayout[4096]{};

	// --- Search tab ---
	char m_aSearchBuf[64] = {0};
	bool m_SearchFocused = false;
	int m_aSearchResultPanel[MAX_SEARCH_RESULTS];
	int m_aSearchResultRow[MAX_SEARCH_RESULTS];
	int m_NumSearchResults = 0;
	int m_DragSearchSliderIndex = -1;
	float m_aSearchHoverAnim[MAX_SEARCH_RESULTS];
	float m_aSearchToggleAnim[MAX_SEARCH_RESULTS];
	float m_aSearchSliderAnim[MAX_SEARCH_RESULTS];

	// --- Modern GUI State ---
	int m_ModernActiveCat = 0;
	float m_ModernActiveCatY = 0.0f;
	float m_ModernTabSwitchAnim = 1.0f;
	float m_ModernScroll = 0.0f;
	float m_ModernScrollTarget = 0.0f;
	float m_ModernCatHoverAnim[NUM_PANELS] = {0};
	float m_ModernCatAnim[NUM_PANELS] = {0};
	float m_ModernCardHoverAnim[NUM_PANELS][MAX_PANEL_ROWS] = {};
	float m_ModernCardToggleAnim[NUM_PANELS][MAX_PANEL_ROWS] = {};
	float m_ModernChevronAnim[NUM_PANELS][MAX_PANEL_ROWS] = {};
	float m_ModernSearchHoverAnim = 0.0f;
	float m_ModernSearchFocusAnim = 0.0f;
	float m_ModernThemeHoverAnim = 0.0f;
	bool m_ModernDragging = false;
	vec2 m_ModernDragOffset = vec2(0.0f, 0.0f);
	vec2 m_ModernWinPos = vec2(0.0f, 0.0f);
	vec2 m_ModernWinTargetPos = vec2(0.0f, 0.0f);

	// --- Unified Inline Expansion ---
	int m_ExpandedPanel = -1;
	int m_ExpandedRow = -1;
	float m_ExpandAnim[NUM_PANELS][MAX_PANEL_ROWS] = {0};
	bool m_WaitingForInlineBind = false;
	int m_InlineBindPanel = -1;
	int m_InlineBindRow = -1;
	int *m_pDragSettingValue = nullptr;
	int m_DragSettingMin = 0, m_DragSettingMax = 0, m_DragSettingStep = 1;
	float m_DragSettingTrackX = 0.0f;
	float m_DragSettingTrackW = 0.0f;

	std::array<MioBehavior::CObserver, MAX_CLIENTS> m_aBehaviorObservers{};
	std::array<int, MAX_CLIENTS> m_aBehaviorReported{};
	std::array<int, MAX_CLIENTS> m_aBehaviorIdentity{};
	int m_BehaviorLastReport = 0;
	bool m_BehaviorEnabled = false;
	int m_BehaviorConnection = -1;
	int m_BehaviorNextClient = 0;

	// --- HUD Maker ---
	struct SHudElement
	{
		int m_Type = 0;
        bool m_Enabled=true;
		float m_X = 50.0f, m_Y = 50.0f, m_Scale = 100.0f;
		char m_aText[32] = "";
		int m_ColorPacked = -1;
		bool m_ColorRainbow = false;
		int m_BgColorPacked = -1;
		bool m_BgColorRainbow = false;
		int m_BgColor = -1;

		int m_Color = -1;
		int m_ColorIndex = -1;
		int m_BgAlpha = 50;
		int m_BgColorIndex = -1;
	};

    SHudElement m_aHudElements[MAX_HUD_ELEMENTS];
    int m_NumHudElements = 0;
    bool m_HudLayoutLoaded = false;
    bool m_HudAddMenuOpen = false;
    vec2 m_HudAddMenuPos = vec2(20, 64);
    vec2 m_HudSpawnPos = vec2(0, 0);
    float m_HudAddMenuAnim = 0;
    float m_HudAddHover[32]{};
    int m_DraggingHudElement = -1;
    int m_ResizingHudElement = -1;
    int m_SelectedHudElement = -1;
    bool m_EditingHudText = false;
    int m_HudTextCursorPos = 0;
    bool m_HudTextSelected = false;
    vec2 m_HudDragOffset;

    bool m_DraggingHudTextColor = false;
    bool m_DraggingHudBgColor = false;

    int DrawColorSwatchRow(float X, float Y, float Alpha, int CurrentIndex, bool MousePressed, bool &ConsumedClick);
    vec2 m_HudFlyoutDragOffset = vec2(0.0f, 0.0f);

    float PanelBodyHeight(int Panel) const;
    float PanelViewportHeight(int Panel) const;
    void RenderPanelScrollbar(int Panel, vec2 Pos, float Alpha);
    void RenderInlineColor(int &Packed, float X, float Y, float W, float Alpha);
    void InitializePositions(float ScreenW, float ScreenH);
    bool PointInRect(vec2 Point, float X, float Y, float W, float H) const;
    void BringToFront(int Panel);
    void DrawText(float X, float Y, float Size, const char *pText, const ColorRGBA &Color, bool RightAligned = false, float MaxWidth = 0.f);

    void RenderPanel(int Panel, vec2 Pos, float Alpha);
    void RenderClassicTooltip(float Alpha, float ScreenW, float ScreenH);
    void RenderSearchPanel(vec2 Pos, float Alpha);
    void RefreshSearchResults();
    void HandleSearchPanelClick(vec2 Pos);

    void RenderSettingCard(const void *pSettingVoid, float X, float Y, float W, float Alpha);
    void RenderBindCard(int Panel, int Row, const void *pMainRowVoid, float X, float Y, float W, float Alpha);

    void RenderModernGUI(float Alpha);
    void RenderModernModule(int Panel, int Row, float X, float Y, float W, float Alpha);
    float GetModernModuleHeight(int Panel, int Row) const;
    void HandleModernClick();
    void HandleModernRightClick();

    void DrawShaderRoundRect(float X, float Y, float W, float H, const ColorRGBA &Color, int Corners, float Radius, float BorderWidth = 0.0f, const ColorRGBA &BorderColor = ColorRGBA(0, 0, 0, 0));
    void DrawLiquidGlassRect(float X, float Y, float W, float H, const ColorRGBA &BaseColor, const ColorRGBA &AccentColor, float Radius, float BorderWidth = 1.2f, const ColorRGBA &BorderColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), float RimIntensity = 0.85f, float GlassVolume = 0.90f);
    void DrawShaderShadow(float X, float Y, float W, float H, float Radius, float ShadowSize, float ShadowAlpha);

    // Mio phone: always-available on-screen buttons (left edge, vertically
    // centered): open the ClickGUI and toggle the fly function with one
    // tap, in any control mode (touch, mouse, gamepad).
    void MioRenderTouchButtons();
    bool MioTouchButton(const char *pLabel, float Y, float Size, bool Active, bool &WasPressed, bool AnyPressed, const vec2 &MousePx);
    bool m_TouchFlyBtnPressed = false;
    bool m_TouchGuiBtnPressed = false;

    float m_aaArrowAnim[NUM_PANELS][MAX_PANEL_ROWS] = {};
    void HandleSearchPanelRightClick(vec2 Pos);
    void DrawHsvWheel(vec2 Center, float Radius, float DrawAlpha, int &TargetPacked, bool &DraggingFlag);

    void RenderHudFlyout(float Alpha);
    void HandleMouseDown();
    void HandleMouseUp();
    void HandleRightClick();
    void UpdateSlider(int Panel, int RowIndex);
    SGlowFlyoutLayout ComputeGlowFlyoutLayout() const;

    // HUD Maker
    void LoadHudLayout();
    void SaveHudLayout();
    const char *HudElementTypeName(int Type) const;
    void HudElementPreviewText(int Type, const char *pCustomText, char *pOut, int OutSize) const;
    void RenderHudEditor(float ScreenW, float ScreenH);
    void HandleHudEditorMouseDown();
    void HandleHudEditorRightClick();
    void HandleHudEditorMouseUp();
    void RenderHudPropWindow(float Alpha);
    bool HandleHudEditorInput(const IInput::CEvent &Event);
};

#endif
