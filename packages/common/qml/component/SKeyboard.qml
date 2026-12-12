// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SKeyboard — the shared on-screen keyboard sheet (see docs/31).
//
// A solid bottom panel with the field row on top (what you type stays
// readable), QWERTY + symbol pages, and an Enter/Hide control row.  The host
// owns the strings: it binds the field texts in, switches activeField from
// fieldActivated, and appends/clears from the key signals.  One-field entry
// leaves label2 empty; password2/password1 mask the display only.
import QtQuick 2.0
import "common"

Item {
    id: root
    STheme { id: theme }

    // field configuration (host-bound, display only)
    property string label1: ""
    property string label2: ""
    property string text1: ""
    property string text2: ""
    property string placeholder1: ""
    property string placeholder2: ""
    property bool password1: false
    property bool password2: false
    property string hintText: ""
    property bool enterEnabled: true
    property int activeField: 1

    signal keyPressed(string ch)
    signal backspacePressed()
    signal clearPressed()
    signal enterPressed()
    signal hidePressed()
    signal fieldActivated(int field)

    // internal keypad state
    property bool shiftOn: false
    property bool keySymbols: false
    // Password reveal: the Show button in the active password field
    // toggles this; hiding the sheet resets it to masked.
    property bool revealed: false

    Rectangle {
        anchors.fill: parent
        color: "#66000000"
        MouseArea {
            anchors.fill: parent
            onClicked: root.hidePressed()
        }
    }
    Rectangle {
        id: panel
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 10
        width: Math.min(parent.width - 48, 1240)
        height: 450
        radius: 16
        color: "#141414"
        border.color: theme.panelBorder
        border.width: 1

        QText {
            visible: root.label1 !== ""
            x: 24
            y: 16; height: 56
            anchors.verticalCenter: field1.verticalCenter
            text: root.label1
            font.pixelSize: theme.fontSizeButton
            color: theme.textDim
        }
        Rectangle {
            id: field1
            x: 120; y: 16
            width: root.label2 !== "" ? panel.width * 0.42 : panel.width - 224
            height: 56; radius: 10
            color: root.activeField === 1 ? theme.rowBg : theme.panelBg
            border.color: root.activeField === 1 ? theme.stateOn : theme.panelBorder
            border.width: 2
            MouseArea {
                anchors.fill: parent
                onClicked: { root.activeField = 1; root.fieldActivated(1) }
            }
            SLabel {
                x: 14; anchors.verticalCenter: parent.verticalCenter
                width: parent.width - 28 - (showBtn1.visible ? 88 : 0)
                text: root.text1 !== ""
                      ? (root.password1 && !root.revealed ? new Array(root.text1.length + 1).join("*") : root.text1)
                      : root.placeholder1
                fontSize: 28
                textColor: root.text1 !== "" ? theme.textPrimary : theme.textMuted
                elideText: true
            }
            SButton {
                id: showBtn1
                visible: root.password1 && root.activeField === 1
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                width: 80; height: 40; radius: 8
                label: root.revealed ? qsTr("Hide") : qsTr("Show")
                fontSize: 18
                labelInset: -1
                bg: theme.rowBg
                bgPressed: theme.panelBg
                borderColor: theme.panelBorder
                beepOnClick: true
                onClicked: root.revealed = !root.revealed
            }
        }
        QText {
            visible: root.label2 !== ""
            x: panel.width * 0.42 + 144; y: 16; height: 56
            anchors.verticalCenter: field2.verticalCenter
            text: root.label2
            font.pixelSize: theme.fontSizeButton
            color: theme.textDim
        }
        Rectangle {
            id: field2
            visible: root.label2 !== ""
            x: panel.width * 0.42 + 190; y: 16
            width: panel.width * 0.58 - 310
            height: 56; radius: 10
            color: root.activeField === 2 ? theme.rowBg : theme.panelBg
            border.color: root.activeField === 2 ? theme.stateOn : theme.panelBorder
            border.width: 2
            MouseArea {
                anchors.fill: parent
                onClicked: { root.activeField = 2; root.fieldActivated(2) }
            }
            SLabel {
                x: 14; anchors.verticalCenter: parent.verticalCenter
                width: parent.width - 28 - (showBtn2.visible ? 88 : 0)
                text: root.text2 !== ""
                      ? (root.password2 && !root.revealed ? new Array(root.text2.length + 1).join("*") : root.text2)
                      : root.placeholder2
                fontSize: 28
                textColor: root.text2 !== "" ? theme.textPrimary : theme.textMuted
                elideText: true
            }
            SButton {
                id: showBtn2
                visible: root.password2 && root.activeField === 2
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                width: 80; height: 40; radius: 8
                label: root.revealed ? qsTr("Hide") : qsTr("Show")
                fontSize: 18
                labelInset: -1
                bg: theme.rowBg
                bgPressed: theme.panelBg
                borderColor: theme.panelBorder
                beepOnClick: true
                onClicked: root.revealed = !root.revealed
            }
        }
        SButton {
            x: panel.width - 104; y: 20; width: 80; height: 48
            radius: 10
            label: qsTr("Hide")
            fontSize: 20
            labelInset: -1
            bg: theme.rowBg
            bgPressed: "#3A3A3A"
            borderColor: theme.panelBorder
            beepOnClick: true
            onClicked: { root.revealed = false; root.hidePressed() }
        }
        QText {
            visible: root.hintText !== ""
            x: 24; y: 80
            width: panel.width - 48
            text: root.hintText
            font.pixelSize: theme.fontSizeBody
            color: theme.textMuted
            elide: Text.ElideRight
        }

        // QWERTY letter rows, or the symbol page (every printable ASCII
        // punctuation mark).  Keys are plain rectangles: no focus widgets,
        // so nothing can steal the touch.  Nested Repeaters: the inner one
        // reads the OUTER model's string through a delegate property.
        Repeater {
            model: root.keySymbols
                   ? ["!@#$%^&*()", "[]{}<>/\\^_\u0060", ":;'\",.?+=~|", "1234567890"]
                   : ["1234567890.", "qwertyuiop_", "asdfghjkl-", "zxcvbnm"]
            delegate: Row {
                property string keyRow: modelData
                anchors.horizontalCenter: parent.horizontalCenter
                y: 108 + index * 66
                spacing: 8
                Repeater {
                    model: keyRow.length
                    delegate: Rectangle {
                        property string keyChar: keyRow.charAt(index)
                        width: (panel.width - 48 - (keyRow.length - 1) * 8) / keyRow.length
                        height: 58
                        radius: 10
                        color: theme.rowBg
                        QText {
                            anchors.centerIn: parent
                            text: root.shiftOn ? keyChar.toUpperCase() : keyChar
                            font.pixelSize: 26
                            color: theme.textPrimary
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.keyPressed(root.shiftOn ? keyChar.toUpperCase() : keyChar)
                        }
                    }
                }
            }
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 376
            spacing: 8
            SButton {
                width: 150; height: 58; radius: 10
                fontSize: theme.fontSizeButton
                label: root.keySymbols ? "ABC" : "#+="
                labelInset: -1
                bg: theme.rowBg
                borderWidth: 0
                onClicked: root.keySymbols = !root.keySymbols
            }
            SButton {
                width: 150; height: 58; radius: 10
                fontSize: theme.fontSizeButton
                label: "Shift"
                labelInset: -1
                selected: root.shiftOn
                bg: theme.rowBg
                bgSelected: "#0E5C8A"
                borderWidth: 0
                onClicked: root.shiftOn = !root.shiftOn
            }
            SButton {
                width: 360; height: 58; radius: 10
                fontSize: theme.fontSizeButton
                label: "Space"
                labelInset: -1
                bg: theme.rowBg
                borderWidth: 0
                onClicked: root.keyPressed(" ")
            }
            Rectangle {
                width: 170; height: 58; radius: 10; color: theme.rowBg
                QText { anchors.centerIn: parent; text: "Delete"; font.pixelSize: theme.fontSizeButton; color: theme.textPrimary }
                MouseArea {
                    anchors.fill: parent
                    onClicked: root.backspacePressed()
                    onPressAndHold: root.clearPressed()
                }
            }
            SButton {
                width: 190; height: 58; radius: 10
                fontSize: theme.fontSizeButton
                label: qsTr("Enter")
                labelInset: -1
                bg: "#0E5C8A"
                bgPressed: "#0A4A70"
                borderWidth: 0
                textColor: "#FFFFFF"
                beepOnClick: true
                buttonEnabled: root.enterEnabled
                onClicked: root.enterPressed()
            }
        }
    }
}
