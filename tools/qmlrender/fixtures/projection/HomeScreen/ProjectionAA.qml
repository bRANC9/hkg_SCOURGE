import QtQuick 2.0

// Render fixture for AppProjection/qml/main.qml compDummyArea5W: 640x720
// right-side panel shown after an Android Auto connection.
Rectangle {
    property bool requested: false
    width: 640
    height: 720
    color: "#0d151d"

    Rectangle {
        x: 0; y: 0; width: parent.width; height: 58
        color: "#111c26"
        Rectangle { x: 0; y: parent.height - 1; width: parent.width; height: 1; color: "#223342" }
        Text {
            x: 22; anchors.verticalCenter: parent.verticalCenter
            text: "APP PROJECTION  ·  ANDROID AUTO"
            color: "#6c8192"; font.pixelSize: 12; font.letterSpacing: 2
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 142
        text: "Android Auto"
        color: "#f2f6f9"; font.pixelSize: 51; font.bold: true
    }

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 297
        width: 156; height: 156; radius: 40
        color: "#102b23"
        border.width: 1; border.color: "#2f7a5c"
        Text { anchors.centerIn: parent; text: "AA"; color: "#66d9a0"; font.pixelSize: 44; font.bold: true }
    }
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 476
        text: "pro_ic_aa.png"
        color: "#5b7182"; font.pixelSize: 12
    }

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 537
        width: 520; height: 58; radius: 12
        color: "#101b24"; border.width: 1; border.color: "#223342"
        Text {
            anchors.centerIn: parent
            text: "Pixel 8 · wireless"
            color: "#d8e2ea"; font.pixelSize: 24
        }
    }
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 606
        text: "strDevName · 42 px, elided"
        color: "#5b7182"; font.pixelSize: 12
    }
}
