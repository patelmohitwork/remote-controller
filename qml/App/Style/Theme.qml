pragma Singleton
import QtQuick

// Design tokens for Remote Expert (white theme).
// Derived from Tailwind config and Chromium DOM measurements (spec_host.json / spec_launcher.json).
QtObject {
    readonly property int designWidth: 1280
    readonly property int designHeight: 1024
    readonly property int cardWidth: 576
    readonly property int launcherCardHeight: 554
    readonly property int hostCardHeight: 826
    readonly property int viewerWidth: 1120
    readonly property int viewerHeight: 700
    readonly property int viewerMinWidth: 640
    readonly property int viewerMinHeight: 420
    readonly property int chatPanelWidth: 340
    readonly property int chatWindowWidth: 380
    readonly property int chatWindowHeight: 580
    readonly property int chatMinWidth: 320
    readonly property int chatMinHeight: 420
    readonly property int pillHandleHeight: 28
    readonly property int floatingToolbarHeight: 44
    readonly property int floatingBtnHeight: 32
    readonly property int hudHeight: 34
    readonly property int liveDotSize: 7
    readonly property int unreadDotSize: 7
    readonly property int sendBtnSize: 36
    readonly property int titleBarHeight: 45
    readonly property int iconBadgeSize: 24
    readonly property int winBtnSize: 28
    readonly property int savedBoxHeight: 96
    readonly property int statusBadgeHeight: 26
    readonly property int addressRowHeight: 36
    readonly property int addressListHeight: 149
    readonly property int buttonLgHeight: 46
    readonly property int buttonPrimaryHeight: 44
    readonly property int chevronWidth: 10
    readonly property int chevronHeight: 5
    readonly property int chevronRightInset: 15
    readonly property int fieldPaddingH: 13
    readonly property int badgePaddingH: 9
    readonly property int badgePaddingV: 5
    readonly property int dividerHeight: 1
    readonly property int iconSizeSm: 12
    readonly property int iconSizeMd: 14
    readonly property int iconSizeBtn: 15
    readonly property int iconSizeLg: 18

    // colors (exact Material-3-inspired white/teal tokens from source HTML)
    readonly property color bg: "#F7FAFA"
    readonly property color surface: "#FFFFFF"
    readonly property color surfaceLow: "#F1F4F4"
    readonly property color divider: "#EBEEEF"
    readonly property color surfaceHigh: "#E6E9E9"
    readonly property color surfaceHighest: "#E0E3E3"
    readonly property color border: "#BEC8CA"
    readonly property color borderStrong: "#6F797A"
    readonly property color text: "#181C1D"
    readonly property color textMuted: "#3F494A"
    readonly property color placeholder: "#3F494A"
    readonly property color accent: "#00555D"
    readonly property color accentHover: "#0E6F78"
    readonly property color accentPressed: "#004046"   // assumed (conf 0.65)
    readonly property color accentInk: "#FFFFFF"
    readonly property color secondaryContainer: "#C7E5E9"
    readonly property color secondaryContainerHover: Qt.darker(secondaryContainer, 1.07)   // derived
    readonly property color secondaryContainerPressed: Qt.darker(secondaryContainer, 1.15)   // derived
    readonly property color secondaryContainerInk: "#4B676B"
    readonly property color danger: "#BA1A1A"
    readonly property color dangerInk: "#FFFFFF"
    readonly property color dangerSoft: "#FFDAD6"
    readonly property color chevron: "#6B7280"
    readonly property color shadowColor: "#0D000000"   // rgba(0, 0, 0, 0.05)
    readonly property color shadowStrong: "#24000000"  // rgba(0, 0, 0, 0.14)
    readonly property color live: "#16A34A"
    readonly property color liveSoft: "#DCFCE7"
    readonly property color liveInk: "#15803D"
    readonly property color canvasBg: "#10171B"
    readonly property color canvasSurface: "#172127"
    readonly property color canvasBorder: "#25343C"
    readonly property color canvasText: "#E2EAEC"
    readonly property color canvasTextMuted: "#8AA0A7"
    readonly property color glassBg: "#F2FFFFFF"
    readonly property color glassBorder: "#C8D3D5"
    readonly property color bubbleIncoming: "#F1F4F4"
    readonly property color bubbleOutgoing: "#00555D"
    readonly property color bubbleSystem: "#EBEEEF"
    readonly property color toolbarBtnActive: "#C7E5E9"
    readonly property color dangerSoftHover: "#FFCBC5"
    readonly property color dangerSoftPressed: "#FFB4AB"
    readonly property color toastBg: "#E6181C1D"
    readonly property int motionNormal: 200
    readonly property int toastDuration: 2200

    // spacing
    readonly property int spaceXs: 4
    readonly property int spaceSm: 8
    readonly property int spaceMd: 12
    readonly property int spaceLg: 16
    readonly property int spaceXl: 24
    readonly property int spacePageMargin: 32

    // radii
    readonly property int radiusSm: 6
    readonly property int radiusControl: 8
    readonly property int radiusMd: 12
    readonly property int radiusLg: 16
    readonly property int radiusPill: 999

    // sizes
    readonly property int controlHeight: 38
    readonly property int controlHeightSm: 36
    readonly property int controlPadding: 12
    readonly property int controlSpacing: 8
    readonly property int touchTarget: 44
    readonly property int borderWidth: 1
    readonly property int focusRingWidth: 2
    readonly property int motionFast: 120
    readonly property real disabledOpacity: 0.6

    // typography (exact QFontDatabase family names)
    readonly property string fontDisplay: "Red Hat Display"
    readonly property string fontSans: "Instrument Sans"
    readonly property string fontMono: "Source Code Pro"
    readonly property string fontIcon: "Material Symbols Outlined"

    readonly property font headlineLg: Qt.font({
        family: fontDisplay,
        pixelSize: 24,
        weight: Font.Bold,
        letterSpacing: -0.25
    })
    readonly property real lhHeadlineLg: 32

    readonly property font headlineMd: Qt.font({
        family: fontSans,
        pixelSize: 18,
        weight: Font.DemiBold,
        letterSpacing: -0.1
    })
    readonly property real lhHeadlineMd: 24

    readonly property font titleMd: Qt.font({
        family: fontSans,
        pixelSize: 15,
        weight: Font.DemiBold
    })
    readonly property real lhTitleMd: 20

    readonly property font bodyMd: Qt.font({
        family: fontSans,
        pixelSize: 14,
        weight: Font.Normal,
        hintingPreference: Font.PreferNoHinting
    })
    readonly property real lhBodyMd: 20

    readonly property font bodySm: Qt.font({
        family: fontSans,
        pixelSize: 12,
        weight: Font.Normal,
        letterSpacing: 0.1,
        hintingPreference: Font.PreferNoHinting
    })
    readonly property real lhBodySm: 16

    readonly property font labelLg: Qt.font({
        family: fontSans,
        pixelSize: 14,
        weight: Font.DemiBold
    })
    readonly property real lhLabelLg: 20

    readonly property font labelMd: Qt.font({
        family: fontSans,
        pixelSize: 13,
        weight: Font.Medium,
        letterSpacing: 0.1,
        hintingPreference: Font.PreferNoHinting
    })
    readonly property real lhLabelMd: 18

    readonly property font labelSm: Qt.font({
        family: fontSans,
        pixelSize: 12,
        weight: Font.Medium,
        letterSpacing: 0.2,
        hintingPreference: Font.PreferNoHinting
    })
    readonly property real lhLabelSm: 16

    readonly property font monoMd: Qt.font({
        family: fontMono,
        pixelSize: 13,
        weight: Font.Medium,
        hintingPreference: Font.PreferNoHinting
    })
    readonly property real lhMonoMd: 18

    readonly property font iconSm: Qt.font({
        family: fontIcon,
        pixelSize: iconSizeSm,
        weight: Font.Normal
    })
    readonly property font iconMd: Qt.font({
        family: fontIcon,
        pixelSize: iconSizeMd,
        weight: Font.Normal
    })
    readonly property font iconBtn: Qt.font({
        family: fontIcon,
        pixelSize: iconSizeBtn,
        weight: Font.DemiBold
    })
    readonly property font iconLg: Qt.font({
        family: fontIcon,
        pixelSize: iconSizeLg,
        weight: Font.DemiBold
    })

    // control contract roles (App.Controls)
    readonly property color surfaceHover: surfaceLow
    readonly property color surfacePressed: surfaceHigh
    readonly property color dangerHover: Qt.darker(danger, 1.1)
    readonly property color dangerPressed: Qt.darker(danger, 1.2)
    readonly property color focusRing: alpha(accent, 0.4)
    readonly property color track: borderStrong
    readonly property color knob: surface
    readonly property font fontControl: labelLg
    readonly property font fontInput: bodyMd

    function alpha(c: color, a: real): color {
        return Qt.rgba(c.r, c.g, c.b, a);
    }
}
