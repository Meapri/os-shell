// A tray icon the way Qt applications make one
import QtQuick
import Qt.labs.platform as Platform

Window {
    visible: true
    width: 200; height: 100
    title: "Qt tray app"
    Platform.SystemTrayIcon {
        visible: true
        tooltip: "Qt 도구"
        icon.name: "firefox"
        icon.source: "image://none/x"
        menu: Platform.Menu {
            Platform.MenuItem { text: "설정(&S)…"; onTriggered: console.log("clicked settings") }
            Platform.MenuSeparator {}
            Platform.MenuItem { text: "켜기"; checkable: true; checked: true }
            Platform.Menu { title: "더 보기"; Platform.MenuItem { text: "하위" } }
        }
        onActivated: reason => console.log("activated", reason)
    }
}
