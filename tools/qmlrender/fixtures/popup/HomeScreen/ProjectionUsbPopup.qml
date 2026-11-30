import QtQuick 2.0

// Render fixture for SystemPopup/qml_eco3.0/typeA.qml in the
// STR_CST_BTN_USB_AA_CP case: a single info popup over the dimmed home screen.
// The AA/CarPlay row is the proposed addition next to the USB-cable message.
Rectangle {
    property bool requested: false
    width: 1280
    height: 720
    color: "#070a0d"

    // dimmed home-screen grid hint
    Grid {
        anchors.fill: parent
        anchors.margins: 48
        columns: 6
        spacing: 28
        Repeater {
            model: 18
            Rectangle {
                width: 150; height: 120; radius: 14
                color: "#0d1419"
                border.width: 1; border.color: "#16212a"
            }
        }
    }
    Rectangle { anchors.fill: parent; color: "#000000"; opacity: 0.55 }

    Rectangle {
        anchors.centerIn: parent
        width: 760; height: 470; radius: 18
        color: "#121a21"
        border.width: 1; border.color: "#2b3a46"

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 28
            width: 54; height: 54; radius: 27
            color: "#123044"; border.width: 1; border.color: "#2f6f8a"
            Text { anchors.centerIn: parent; text: "i"; color: "#7fd4ff"; font.pixelSize: 28; font.bold: true }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 104
            width: 620
            height: 80
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            text: "Please connect a phone that supports Android Auto\nor Apple CarPlay via an approved USB cable."
            color: "#e8eef4"; font.pixelSize: 23; lineHeight: 31
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 196
            spacing: 42

            Column {
                spacing: 4
                Rectangle {
                    width: 46; height: 46; radius: 23
                    color: "#1d2e3d"; border.width: 1; border.color: "#3a5064"
                    Text { anchors.centerIn: parent; text: "USB"; color: "#9fc4dd"; font.pixelSize: 11; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "cable"; color: "#9fc4dd"; font.pixelSize: 10 }
            }
            Column {
                spacing: 4
                Rectangle {
                    width: 46; height: 46; radius: 23
                    color: "#102735"; border.width: 1; border.color: "#2f6f8a"
                    Text { anchors.centerIn: parent; text: "))) "; color: "#6cc7f0"; font.pixelSize: 13; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "Wi-Fi AP"; color: "#6cc7f0"; font.pixelSize: 10 }
            }
            Column {
                spacing: 4
                Rectangle {
                    width: 46; height: 46; radius: 23
                    color: "#1a2433"; border.width: 1; border.color: "#3b4f6b"
                    Text { anchors.centerIn: parent; text: "ᛒ"; color: "#9fb6d8"; font.pixelSize: 20; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "Bluetooth"; color: "#9fb6d8"; font.pixelSize: 10 }
            }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 266
            text: "BT: SCOURGE-AA   ·   AP: SCOURGE-AA"
            color: "#a9bccb"; font.pixelSize: 15
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 306
            spacing: 34

            Column {
                spacing: 4
                Rectangle {
                    width: 46; height: 46; radius: 23
                    color: "#123026"; border.width: 1; border.color: "#2f7a5c"
                    Text { anchors.centerIn: parent; text: "AA"; color: "#66d9a0"; font.pixelSize: 15; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "Android Auto"; color: "#66d9a0"; font.pixelSize: 10 }
            }
            Column {
                spacing: 4
                Rectangle {
                    width: 46; height: 46; radius: 23
                    color: "#102735"; border.width: 1; border.color: "#2f6f8a"
                    Text { anchors.centerIn: parent; text: "CP"; color: "#6cc7f0"; font.pixelSize: 15; font.bold: true }
                }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: "CarPlay"; color: "#6cc7f0"; font.pixelSize: 10 }
            }
        }

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 22
            width: 680; height: 54; radius: 10
            color: "#0b1117"; border.width: 1; border.color: "#334653"
            Text { anchors.centerIn: parent; text: "OK"; color: "#e8eef4"; font.pixelSize: 21; font.bold: true }
        }
    }
}
