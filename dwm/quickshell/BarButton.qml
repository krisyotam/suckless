import QtQuick

Rectangle {
    id: button
    property string label: ""
    property bool alignLeft: false
    property bool selected: false
    property bool icon: false
    property color foreground: "#f5f5f7"
    signal clicked(var mouse)
    signal wheel(var wheel)
    implicitWidth: text.implicitWidth + 16
    implicitHeight: 25
    radius: 6
    color: selected ? "#35ffffff" : area.containsMouse ? "#20ffffff" : "transparent"
    Behavior on color { ColorAnimation { duration: 110 } }

    Text {
        id: text
        anchors.verticalCenter: parent.verticalCenter
        anchors.horizontalCenter: button.alignLeft ? undefined : parent.horizontalCenter
        anchors.left: button.alignLeft ? parent.left : undefined
        anchors.leftMargin: 12
        text: button.label
        color: button.foreground
        font.family: button.icon ? "Symbols Nerd Font" : "Inter"
        font.pixelSize: button.icon ? 15 : 12
        font.weight: button.selected ? Font.DemiBold : Font.Medium
        renderType: Text.NativeRendering
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        cursorShape: Qt.PointingHandCursor
        onClicked: mouse => button.clicked(mouse)
        onWheel: wheel => button.wheel(wheel)
    }
}
