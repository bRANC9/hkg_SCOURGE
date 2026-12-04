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
    property string tileTitle: ""
    property string tileGlyph: ""
    // The package's own icon (the same PNG the factory tile uses), when the manifest
    // names one.  Empty means "draw the glyph" - the launcher never invents art.
    property string tileIcon: ""
    // Optional bus-style illustration for signal/monitor apps.
    property bool signalIcon: false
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
            anchors.margins: 4
            source: root.tileIcon
            visible: root.tileIcon !== "" && status === Image.Ready
            fillMode: Image.PreserveAspectFit
            smooth: true
        }
        SLabel {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            visible: root.tileIcon === "" || appIcon.status === Image.Error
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
        textColor: theme.textPrimary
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
