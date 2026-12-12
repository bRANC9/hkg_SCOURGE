// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SButton — the one button every SCOURGE page uses.
//
// Before this existed each page hand-rolled the same rectangle+QText+MouseArea
// (WifiButton, TweaksButton, Wifi1bButton, four inline pills in BatteryPage, a
// dozen in AmbientPage).  The copies drifted: two of them already shipped
// different BatteryTile.qml into the same installed path.
//
// Two visual presets are covered by properties, so a page picks a look by
// setting values instead of copying code:
//   nav  (WifiPage):    radius 10, height 54, fontSize 24
//   pill (BatteryPage): radius 21, height 42, fontSize 18, flat grey
// Vendor QText stays the text element: the OEM font metrics and the car's Qt5
// are what the head unit actually renders.
import QtQuick 2.0
import "common"

Item {
    id: root
    // Design tokens, declared as a child: a QML file has exactly one root element.
    STheme { id: theme }
    width: 180
    height: theme.buttonHeight

    property string label: ""
    property bool selected: false
    property bool buttonEnabled: true
    signal clicked()

    // look (defaults come from STheme; a page only overrides what differs)
    property int radius: theme.radiusButton
    property int fontSize: theme.fontSizeButton
    property string bg: theme.panelBg
    property string bgSelected: theme.selection
    property string bgPressed: "#3A3A3A"
    property string borderColor: theme.panelBorder
    property string borderSelected: theme.selectionBorder
    property string textColor: theme.textPrimary
    property real disabledOpacity: 0.35
    property bool elideText: true
    // Styleguide §4 interaction, the same one BatteryTile/AmpientPage hand-rolled:
    // a slide-off cancels the click, and a real click may play the OEM beep.
    property bool beepOnClick: false
    property bool pressActive: false
    // How much horizontal room the label leaves inside the button.  A page whose
    // label was previously unconstrained can pass 0 instead of widening the body.
    property int labelInset: 16
    property int borderWidth: 1
    // The vendor QText carries the OEM bold face (HKMC_FONT_B).
    property bool textBold: false

    opacity: buttonEnabled ? 1.0 : disabledOpacity

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: root.selected ? root.bgSelected : (mouse.pressed ? root.bgPressed : root.bg)
        border.color: root.selected ? root.borderSelected : root.borderColor
        border.width: root.borderWidth
    }

    QText {
        anchors.centerIn: parent
        // labelInset < 0 means "no constraint": the label keeps its natural width
        // and is centred, which is how the pre-SButton hand-rolled buttons laid
        // out (a bounded width re-flows the glyphs by a pixel at 1280).
        width: root.labelInset >= 0 ? parent.width - root.labelInset : implicitWidth
        text: root.label
        font.pixelSize: root.fontSize
        textBold: root.textBold
        color: root.textColor
        horizontalAlignment: Text.AlignHCenter
        elide: root.elideText ? Text.ElideRight : Text.ElideNone
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        enabled: root.buttonEnabled
        onPressed: root.pressActive = true
        onPositionChanged: if (!containsMouse) root.pressActive = false
        onReleased: {
            if (root.pressActive) {
                // QML_Handler/HMIEVENTS are the vendor singletons; the render
                // harness has neither, so the beep is best-effort by design.
                if (root.beepOnClick
                        && typeof QML_Handler !== "undefined"
                        && typeof HMIEVENTS !== "undefined")
                    QML_Handler.qmlSendEvtKey(HMIEVENTS.EVT_HOME_SOUND_BEEP_PLAY)
                root.clicked()
            }
            root.pressActive = false
        }
    }
}
