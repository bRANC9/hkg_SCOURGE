// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// CAND_PAYLOAD_260128
import QtQuick 2.0
import "common"
import HMIEVENTS 1.0
import AppHome_Enum 1.0

// Home-screen tile for the CAN monitor.  The icon is drawn in QML on purpose:
// no PNG to generate, no image pipeline, and it stays crisp at every DPI.
Item {
    id: root
    width: 306
    height: 249

    STheme { id: theme }

    property bool pressActive: false
    // Reusable inside the SCOURGE apps hub. Defaults preserve the OEM-grid CAN
    // tile; future package tiles only change title/glyph and optionally use the
    // generic glyph face instead of the CAN signal illustration.
    property string tileTitle: "CAN monitor"
    property string tileGlyph: "CAN"
    property bool signalIcon: true
    signal clicked()

    Q_ThemeImage {
        anchors.centerIn: parent
        themeSource: mouseArea.pressed && root.pressActive
                     ? (typeof defineModel !== "undefined" ? defineModel.home_bg_icon_p : "")
                     : (typeof defineModel !== "undefined" ? defineModel.home_bg_icon_n : "")
    }

    Item {
        id: icon
        anchors.top: parent.top
        anchors.topMargin: 51
        anchors.horizontalCenter: parent.horizontalCenter
        width: 99
        height: 99

        Rectangle {
            anchors.fill: parent
            radius: 14
            color: theme.cardBg
            border.color: theme.stateOn
            border.width: 2
        }
        // a bus line with three nodes, and a second quieter one
        Rectangle { visible: root.signalIcon; x: 12; y: 30; width: 75; height: 2; color: theme.stateOn }
        Repeater {
            visible: root.signalIcon
            model: 3
            delegate: Rectangle {
                x: 16 + index * 28; y: 25
                width: 12; height: 12; radius: 6
                color: theme.ok
            }
        }
        Rectangle { visible: root.signalIcon; x: 12; y: 52; width: 75; height: 2; color: theme.panelBorder }
        SLabel {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            text: root.tileGlyph
            fontSize: 22
            textColor: theme.textPrimary
            elideText: false
        }
    }

    SLabel {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: icon.bottom
        anchors.verticalCenterOffset: 38
        text: root.tileTitle
        fontSize: ConstantModel.FONT_SIZE_39
        elideText: false
        horizontalAlignment: Text.AlignHCenter
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        onPressed: root.pressActive = true
        onPositionChanged: if (!containsMouse) root.pressActive = false
        onReleased: {
            if (root.pressActive) {
                QML_Handler.qmlSendEvtKey(HMIEVENTS.EVT_HOME_SOUND_BEEP_PLAY)
                root.clicked()
            }
            root.pressActive = false
        }
    }
}
