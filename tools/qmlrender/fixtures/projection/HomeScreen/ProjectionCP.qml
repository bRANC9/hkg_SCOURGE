import QtQuick 2.0

// Render fixture for AppProjection/qml/main.qml compDummyArea5WCP: 640x720
// right-side panel shown after an Apple CarPlay connection.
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
            text: "APP PROJECTION  ·  APPLE CARPLAY"
            color: "#6c8192"; font.pixelSize: 12; font.letterSpacing: 2
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 142
        text: "Apple CarPlay"
        color: "#f2f6f9"; font.pixelSize: 51; font.bold: true
    }

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 297
        width: 156; height: 156; radius: 40
        color: "#102735"
        border.width: 1; border.color: "#2f6f8a"
        Text { anchors.centerIn: parent; text: "CP"; color: "#6cc7f0"; font.pixelSize: 44; font.bold: true }
    }
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 476
        text: "pro_ic_cp.png"
        color: "#5b7182"; font.pixelSize: 12
    }

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 537
        width: 520; height: 58; radius: 12
        color: "#101b24"; border.width: 1; border.color: "#223342"
        Text {
            anchors.centerIn: parent
            text: "iPhone 15 · wireless"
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
