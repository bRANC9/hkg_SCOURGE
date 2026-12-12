// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCOURGE_LAUNCHER_260128
import QtQuick 2.0
import "common"
import HMIEVENTS 1.0

// The one tile face the launcher uses.  An app manifest only supplies a title and
// a glyph; the geometry, the pressed state, the beep and the theme stay here, so
// a new app cannot look (or behave) different by accident.
Item {
    id: root
    width: 306
    height: 249

    STheme { id: theme }

    property bool pressActive: false
    // The tile face is transparent, so everything on it must follow the
    // vendor day/night theme (the host carousel background does).
    property bool isDay: (typeof AppHomeModel !== "undefined"
                           && AppHomeModel.dayLightSuffix === "#GUI_DAY")
    property string tileTitle: ""
    // The factory launcher icon (an OEM AppHomeScreen image-provider URL from
    // the manifest). The tile face itself is transparent, so the carousel
    // background follows the vendor day/night theme like every stock tile
    // (owner decision, 2026-12-11, replacing the light glyph faces).
    property string tileIcon: ""
    // Optional bus-style illustration for signal/monitor apps.
    property bool signalIcon: false
    signal clicked()

    Item {
        id: icon
        anchors.top: parent.top
        anchors.topMargin: 51
        anchors.horizontalCenter: parent.horizontalCenter
        width: 99
        height: 99

        // Subtle plate behind the glyph, like the stock tile faces: a
        // rounded square a touch larger than the icon, faintly filled and
        // hairline-bordered, flipping with the theme.
        Rectangle {
            anchors.centerIn: parent
            width: 99; height: 99; radius: 22
            color: root.isDay ? Qt.rgba(1, 1, 1, 0.45) : Qt.rgba(1, 1, 1, 0.05)
            border.width: 1.5
            border.color: root.isDay ? Qt.rgba(0, 0, 0, 0.10) : Qt.rgba(1, 1, 1, 0.16)
        }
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

        Image {
            id: appIcon
            anchors.fill: parent
            source: root.tileIcon
            visible: root.tileIcon !== "" && status === Image.Ready
            fillMode: Image.PreserveAspectFit
            smooth: true
            opacity: mouseArea.pressed && root.pressActive ? 0.6 : 1.0
        }
    }

    SLabel {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: icon.bottom
        anchors.verticalCenterOffset: 38
        text: root.tileTitle
        fontSize: ConstantModel.FONT_SIZE_39
        textColor: root.isDay ? "#101418" : theme.textPrimary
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
