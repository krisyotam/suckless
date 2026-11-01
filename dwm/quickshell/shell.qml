import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import Quickshell.Services.SystemTray

ShellRoot {
    id: root
    property var state: ({ready: false, monitors: [], system: {}})
    property date now: new Date()
    signal dismissPopups()
    readonly property var layouts: ["Tile", "Monocle", "Columns", "Floating master", "Deck", "Bottom stack", "Horizontal stack", "Centered master", "Centered horizontal", "Grid", "Dwindle", "Spiral", "Tatami", "Reading", "Tile", "Monocle", "Bottom stack", "Centered master", "Floating master", "Columns", "Deck", "Spiral", "Dwindle", "Row grid"]

    function send(command, monitor, value) {
        bridge.write(JSON.stringify({command: command, monitor: monitor, value: value || 0}) + "\n");
    }
    function run(command) { Quickshell.execDetached(command); }
    function monitorFor(screen) {
        return state.monitors.find(m => m.x === screen.x && m.y === screen.y)
            || {num: -1, tags: 1, occupied: 0, urgent: 0, layout: 0, title: "Desktop", app: "dwm", focused: false};
    }

    Timer { interval: 1000; running: true; repeat: true; onTriggered: root.now = new Date() }
    Process {
        id: bridge
        command: ["/usr/bin/python3", Qt.resolvedUrl("bridge.py").toString().replace("file://", "")]
        running: true
        stdinEnabled: true
        stdout: SplitParser {
            onRead: data => {
                try {
                    const next = JSON.parse(data);
                    if (next.dismiss !== root.state.dismiss) root.dismissPopups();
                    root.state = next;
                }
                catch (error) { console.warn("dwm state:", error); }
            }
        }
        stderr: SplitParser { onRead: data => console.warn("dwm bridge:", data) }
        onExited: retry.restart()
    }
    Timer { id: retry; interval: 2000; onTriggered: bridge.running = true }

    Variants {
        model: Quickshell.screens
        PanelWindow {
            id: bar
            required property var modelData
            property var monitor: root.monitorFor(modelData)
            property bool menuOpen: false
            property bool soundOpen: false
            screen: modelData
            anchors { top: true; left: true; right: true }
            implicitHeight: 34
            exclusiveZone: 34
            color: "transparent"
            focusable: false
            Connections {
                target: root
                function onDismissPopups() { bar.menuOpen = false; bar.soundOpen = false; }
            }
            Shortcut {
                sequence: "Escape"
                enabled: bar.menuOpen || bar.soundOpen
                onActivated: { bar.menuOpen = false; bar.soundOpen = false; }
            }

            Rectangle {
                anchors.fill: parent
                color: "#b51c1c20"
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: "#25ffffff" }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 5

                    BarButton {
                        label: "󰀵"
                        icon: true
                        selected: bar.menuOpen
                        onClicked: { bar.soundOpen = false; bar.menuOpen = !bar.menuOpen; }
                    }
                    Text {
                        text: bar.monitor.app === "dwm" ? "Desktop" : bar.monitor.app
                        color: "#fafafa"
                        font { family: "Inter"; pixelSize: 12; weight: Font.DemiBold }
                        elide: Text.ElideRight
                        Layout.maximumWidth: bar.width < 1300 ? 105 : 170
                        Layout.rightMargin: 8
                    }
                    Rectangle { implicitWidth: 1; implicitHeight: 14; color: "#30ffffff"; Layout.rightMargin: 5 }
                    Row {
                        spacing: 3
                        Repeater {
                            model: 9
                            BarButton {
                                required property int index
                                readonly property int mask: 1 << index
                                readonly property bool occupied: (bar.monitor.occupied & mask) !== 0
                                label: String(index + 1)
                                implicitWidth: 25
                                selected: (bar.monitor.tags & mask) !== 0
                                foreground: (bar.monitor.urgent & mask) ? "#ffb1ab" : selected || occupied ? "#fafafa" : "#8e8e98"
                                Rectangle {
                                    width: 3; height: 3; radius: 2
                                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 2 }
                                    color: "#b6bccb"
                                    visible: occupied && !parent.selected
                                }
                                onClicked: mouse => {
                                    const shift = (mouse.modifiers & Qt.ShiftModifier) !== 0;
                                    root.send(shift ? (mouse.button === Qt.RightButton ? 4 : 3) : (mouse.button === Qt.RightButton ? 2 : 1), bar.monitor.num, mask);
                                }
                            }
                        }
                    }
                    BarButton {
                        label: "󰕰"
                        icon: true
                        onClicked: mouse => root.send(5, bar.monitor.num, mouse.button === Qt.RightButton ? -1 : 1)
                        onWheel: wheel => root.send(5, bar.monitor.num, wheel.angleDelta.y > 0 ? -1 : 1)
                    }
                    Text {
                        visible: bar.width >= 1500
                        text: root.layouts[bar.monitor.layout] || "Layout"
                        color: "#b2b2bc"
                        font { family: "Inter"; pixelSize: 11 }
                    }
                    Item { Layout.fillWidth: true; Layout.minimumWidth: 8 }
                    Text {
                        visible: bar.width >= 1400
                        text: bar.monitor.title
                        color: "#c6c6ce"
                        font { family: "Inter"; pixelSize: 11 }
                        elide: Text.ElideRight
                        Layout.maximumWidth: Math.min(380, bar.width * 0.22)
                    }
                    Item { Layout.fillWidth: true; Layout.minimumWidth: 8 }

                    Row {
                        visible: bar.monitor.focused
                        spacing: 2
                        Repeater {
                            model: SystemTray.items
                            Item {
                                id: tray
                                required property var modelData
                                width: 26; height: 25
                                Image { anchors.centerIn: parent; width: 16; height: 16; source: tray.modelData.icon; fillMode: Image.PreserveAspectFit }
                                MouseArea {
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                                    onClicked: mouse => {
                                        if (mouse.button === Qt.RightButton && tray.modelData.hasMenu)
                                            tray.modelData.display(bar, tray.x, bar.height);
                                        else if (mouse.button === Qt.MiddleButton) tray.modelData.secondaryActivate();
                                        else if (tray.modelData.onlyMenu) tray.modelData.display(bar, tray.x, bar.height);
                                        else tray.modelData.activate();
                                    }
                                }
                            }
                        }
                    }
                    BarButton {
                        label: root.state.system.network === "Wi-Fi" ? "󰤨" : root.state.system.network === "Offline" ? "󰤭" : "󰈀"
                        icon: true
                        onClicked: root.run(["st", "-e", "nmtui"])
                    }
                    BarButton {
                        label: root.state.system.muted ? "󰝟" : "󰕾"
                        icon: true
                        selected: bar.soundOpen
                        onClicked: mouse => {
                            if (mouse.button === Qt.RightButton) root.run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"]);
                            else { bar.menuOpen = false; bar.soundOpen = !bar.soundOpen; }
                        }
                        onWheel: wheel => root.run(["wpctl", "set-volume", "-l", "1", "@DEFAULT_AUDIO_SINK@", wheel.angleDelta.y > 0 ? "5%+" : "5%-"])
                    }
                    BarButton {
                        visible: !!root.state.system.battery
                        label: "󰁹 " + (root.state.system.battery ? root.state.system.battery.percent : 0) + "%"
                    }
                    BarButton {
                        label: "󰍉"
                        icon: true
                        onClicked: root.run(["dmenu_run"])
                    }
                    BarButton {
                        label: "󰕮"
                        icon: true
                        onClicked: { bar.menuOpen = false; bar.soundOpen = !bar.soundOpen; }
                    }
                    BarButton {
                        label: Qt.formatDateTime(root.now, bar.width < 1200 ? "ddd h:mm AP" : "ddd MMM d   h:mm AP")
                        onClicked: { bar.soundOpen = false; bar.menuOpen = !bar.menuOpen; }
                    }
                }
            }

            PopupWindow {
                id: menu
                anchor.window: bar
                anchor.rect.x: 10
                anchor.rect.y: bar.height + 6
                implicitWidth: 250
                implicitHeight: 260
                color: "transparent"
                visible: bar.menuOpen
                grabFocus: true
                onClosed: bar.menuOpen = false
                Rectangle {
                    anchors.fill: parent
                    radius: 12
                    color: "#ec25252b"
                    border.color: "#35ffffff"
                    Column {
                        anchors { fill: parent; margins: 12 }
                        spacing: 5
                        Text { text: "kris · dwm"; color: "#fafafa"; font { family: "Inter"; pixelSize: 13; bold: true } height: 27 }
                        Repeater {
                            model: [
                                {label: "Applications", command: ["dmenu_run"]},
                                {label: "Terminal", command: ["st"]},
                                {label: "Files", command: ["st", "-e", "lf"]},
                                {label: "Network settings", command: ["st", "-e", "nmtui"]},
                                {label: "System actions…", command: ["sysact"]}
                            ]
                            BarButton {
                                required property var modelData
                                width: 226
                                implicitHeight: 30
                                alignLeft: true
                                label: modelData.label
                                onClicked: { bar.menuOpen = false; root.run(modelData.command); }
                            }
                        }
                        BarButton { width: 226; label: "Close"; onClicked: bar.menuOpen = false }
                    }
                }
            }

            PopupWindow {
                anchor.window: bar
                anchor.rect.x: bar.width - width - 10
                anchor.rect.y: bar.height + 6
                implicitWidth: 280
                implicitHeight: 182
                color: "transparent"
                visible: bar.soundOpen
                grabFocus: true
                onClosed: bar.soundOpen = false
                Rectangle {
                    anchors.fill: parent
                    radius: 12
                    color: "#ec25252b"
                    border.color: "#35ffffff"
                    Column {
                        anchors { fill: parent; margins: 16 }
                        spacing: 12
                        Text { text: "Control Center"; color: "#fafafa"; font { family: "Inter"; pixelSize: 13; bold: true } }
                        Text { text: "󰈀  " + (root.state.system.network || "Network"); color: "#c5c5cf"; font { family: "Inter"; pixelSize: 12 } }
                        Row {
                            spacing: 12
                            BarButton { label: "−"; onClicked: root.run(["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%-"]) }
                            BarButton {
                                implicitWidth: 110
                                label: root.state.system.muted ? "Muted" : "Sound  " + (root.state.system.volume === null ? "—" : root.state.system.volume) + "%"
                                onClicked: root.run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"])
                            }
                            BarButton { label: "+"; onClicked: root.run(["wpctl", "set-volume", "-l", "1", "@DEFAULT_AUDIO_SINK@", "5%+"]) }
                        }
                        BarButton { width: 248; label: "Done"; onClicked: bar.soundOpen = false }
                    }
                }
            }
        }
    }
}
