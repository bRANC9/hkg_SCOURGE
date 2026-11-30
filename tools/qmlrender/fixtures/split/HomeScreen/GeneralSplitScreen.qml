import QtQuick 2.0

// Render fixture for the factory BluetoothHMI General_SplitScreen.qml
// CONNECTING_USB branch: 640x720 right-side panel, cable art in the centre.
// The AA/CarPlay badges are the proposed addition (the factory QML currently
// only draws pro_bg_usb here).
Rectangle {
    property bool requested: false
    width: 640
    height: 720
    color: "#080c11"

    Rectangle {
        x: 0; y: 0; width: parent.width; height: 58
        color: "#0d141b"
        Rectangle { x: 0; y: parent.height - 1; width: parent.width; height: 1; color: "#1e2a36" }
        Text {
            x: 24; anchors.verticalCenter: parent.verticalCenter
            text: "SPLIT SCREEN  ·  CONNECTING USB"
            color: "#6f8495"; font.pixelSize: 13; font.letterSpacing: 2
        }
        Text {
            anchors.right: parent.right; anchors.rightMargin: 20
            anchors.verticalCenter: parent.verticalCenter
            text: "640 × 720"; color: "#3c4b58"; font.pixelSize: 12
        }
    }

    // cable artwork placeholder: pro_bg_usb.png is an ASTC asset on the unit
    Rectangle {
        id: cable
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -38
        width: 196; height: 112; radius: 26
        color: "#101a23"
        border.width: 1; border.color: "#2a3a49"

        Rectangle {
            x: 26; y: 26; width: 42; height: 60; radius: 10
            color: "#1d2e3d"; border.width: 1; border.color: "#3a5064"
        }
        Rectangle {
            x: 128; y: 26; width: 42; height: 60; radius: 10
            color: "#1d2e3d"; border.width: 1; border.color: "#3a5064"
        }
        Rectangle {
            x: 66; y: 48; width: 64; height: 16; radius: 8
            color: "#263b4d"
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 86
            text: "pro_bg_usb.png"
            color: "#5c7386"; font.pixelSize: 11
        }
    }

    // proposed row: AA + CarPlay next to the cable
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: cable.bottom
        anchors.topMargin: 34
        width: 238; height: 86; radius: 20
        color: "#0b151d"
        border.width: 1; border.color: "#2d6f8f"

        Row {
            anchors.centerIn: parent
            spacing: 26

            Column {
                spacing: 6
                Rectangle {
                    width: 48; height: 48; radius: 24
                    color: "#123026"; border.width: 1; border.color: "#2f7a5c"
                    Text { anchors.centerIn: parent; text: "AA"; color: "#66d9a0"; font.pixelSize: 16; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "Android Auto"; color: "#66d9a0"; font.pixelSize: 10 }
            }
            Column {
                spacing: 6
                Rectangle {
                    width: 48; height: 48; radius: 24
                    color: "#102735"; border.width: 1; border.color: "#2f6f8a"
                    Text { anchors.centerIn: parent; text: "CP"; color: "#6cc7f0"; font.pixelSize: 16; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "CarPlay"; color: "#6cc7f0"; font.pixelSize: 10 }
            }
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 34
        width: parent.width - 100
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: "Factory branch: cable only.\nThe dashed-coloured AA/CarPlay row is the proposed addition."
        color: "#6f8495"; font.pixelSize: 13; lineHeight: 19
    }
}
