import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omazip

ApplicationWindow {
    id: win
    width: 820
    height: 620
    minimumWidth: 520
    minimumHeight: 400
    visible: true
    title: backend.archiveName !== "" ? backend.archiveName + " — Omazip" : "Omazip"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color muted: theme.colors.muted || theme.foreground
    readonly property bool canExtract: (backend.state === Backend.Ready || backend.state === Backend.Done)
                                       && backend.entries.count > 0
    // 0 asks for an archive, 1 waits for its listing, 2 lists it, and 3 says
    // why an archive couldn't be opened at all.
    readonly property int page: {
        switch (backend.state) {
        case Backend.Empty: return 0
        case Backend.Listing: return 1
        case Backend.Failed: return backend.entries.count > 0 ? 2 : 3
        default: return 2
        }
    }

    // Sizes in the user's language; reading translator.language re-renders
    // them when it changes.
    function size(bytes) {
        return translator.language !== "" ? Qt.locale().formattedDataSize(bytes) : ""
    }

    function problemText() {
        switch (backend.problem) {
        case Backend.ToolMissing:
            return qsTr("Omazip needs bsdtar, from libarchive, and couldn't run it.")
        case Backend.NotFound:
            return qsTr("There's no file at %1.").arg(backend.detail)
        case Backend.Unreadable:
            return qsTr("This isn't an archive Omazip can read.")
        case Backend.FolderReadOnly:
            return qsTr("Can't create a folder in %1.").arg(backend.detail)
        case Backend.NoSpace:
            return qsTr("There isn't enough free space in %1.").arg(backend.detail)
        case Backend.ExtractFailed:
            return qsTr("Extraction failed, so nothing was written.")
        case Backend.PickerFailed:
            return backend.detail
        default:
            return ""
        }
    }
    // The tool's own words, under the message, when they add something.
    readonly property string problemDetail: backend.problem === Backend.Unreadable
                                            || backend.problem === Backend.ExtractFailed ? backend.detail : ""

    function toggleCurrent() {
        if (list.currentIndex < 0)
            return
        backend.entries.toggle(list.currentIndex)
        list.incrementCurrentIndex()
    }

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    // Closing leaves a running extraction to finish; the app quits after it.
    Shortcut { sequence: "Q"; onActivated: win.close() }
    Shortcut { sequence: "O"; enabled: backend.state !== Backend.Extracting; onActivated: backend.pickArchive() }
    Shortcut { sequence: "Space"; enabled: win.canExtract; onActivated: backend.extractAll() }
    Shortcut { sequences: ["Return", "Enter"]; enabled: win.canExtract; onActivated: backend.extractMarked(list.currentIndex) }
    Shortcut { sequence: "X"; enabled: win.page === 2; onActivated: win.toggleCurrent() }
    Shortcut {
        sequence: "A"
        enabled: win.page === 2
        onActivated: backend.entries.setAllMarked(backend.entries.markedCount < backend.entries.count)
    }
    Shortcut { sequence: "S"; enabled: backend.state === Backend.Done; onActivated: backend.reveal() }
    Shortcut {
        sequence: "Escape"
        onActivated: backend.state === Backend.Extracting ? backend.cancel() : backend.dismiss()
    }
    Shortcut { sequence: "Up"; enabled: win.page === 2; onActivated: list.decrementCurrentIndex() }
    Shortcut { sequence: "Down"; enabled: win.page === 2; onActivated: list.incrementCurrentIndex() }
    Shortcut { sequence: "Home"; enabled: win.page === 2; onActivated: list.currentIndex = 0 }
    Shortcut { sequence: "End"; enabled: win.page === 2; onActivated: list.currentIndex = list.count - 1 }
    Shortcut {
        sequence: "PgUp"
        enabled: win.page === 2
        onActivated: list.currentIndex = Math.max(0, list.currentIndex - list.pageRows)
    }
    Shortcut {
        sequence: "PgDown"
        enabled: win.page === 2
        onActivated: list.currentIndex = Math.min(list.count - 1, list.currentIndex + list.pageRows)
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        StackLayout {
            anchors.fill: parent
            currentIndex: win.page

            // Nothing open yet.
            Item {
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 64, 460)
                    spacing: 12

                    Image {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.bottomMargin: 12
                        source: "qrc:/omazip.svg"
                        sourceSize: Qt.size(88, 88)
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: qsTr("Open an archive")
                        font.pixelSize: 26
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: qsTr("Press O to choose one, or drop it here.")
                        color: win.muted
                    }
                    BarButton {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 12
                        text: qsTr("Open…")
                        highlighted: true
                        onClicked: backend.pickArchive()
                    }
                }
            }

            // Reading the archive.
            Item {
                BusyIndicator {
                    anchors.centerIn: parent
                    running: win.page === 1
                }
            }

            // The archive's contents.
            Item {
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 24
                        Layout.bottomMargin: 16
                        spacing: 4

                        Label {
                            objectName: "archiveName"
                            textFormat: Text.PlainText
                            Layout.fillWidth: true
                            text: backend.archiveName
                            font.pixelSize: 22
                            font.bold: true
                            elide: Text.ElideMiddle
                        }
                        Label {
                            objectName: "summary"
                            Layout.fillWidth: true
                            text: qsTr("%Ln files", "", backend.fileCount) + "  ·  " + win.size(backend.totalSize)
                            color: win.muted
                            elide: Text.ElideRight
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: theme.colors.selection
                    }

                    ListView {
                        id: list
                        objectName: "list"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.margins: 8
                        clip: true
                        model: backend.entries
                        currentIndex: count > 0 ? 0 : -1
                        highlightMoveDuration: 0
                        boundsBehavior: Flickable.StopAtBounds
                        readonly property int rowHeight: 36
                        readonly property int pageRows: Math.max(1, Math.floor(height / rowHeight) - 1)
                        ScrollBar.vertical: ScrollBar {}

                        delegate: Rectangle {
                            id: row
                            required property int index
                            required property string name
                            required property real size
                            required property bool isDir
                            required property bool marked
                            required property int depth
                            width: ListView.view.width
                            height: list.rowHeight
                            radius: Math.min(4, theme.radius)
                            color: ListView.isCurrentItem ? theme.colors.selection : "transparent"

                            MouseArea {
                                anchors.fill: parent
                                onClicked: list.currentIndex = row.index
                                onDoubleClicked: backend.entries.toggle(row.index)
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 12

                                // The mark: a box, filled with the accent when marked.
                                Rectangle {
                                    Layout.preferredWidth: 16
                                    Layout.preferredHeight: 16
                                    radius: Math.min(3, theme.radius)
                                    color: row.marked ? theme.accent : "transparent"
                                    border.width: row.marked ? 0 : 1
                                    border.color: win.muted

                                    Label {
                                        anchors.centerIn: parent
                                        visible: row.marked
                                        text: "✓"
                                        color: theme.accentForeground
                                        font.pixelSize: 12
                                        font.bold: true
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        anchors.margins: -8
                                        onClicked: {
                                            list.currentIndex = row.index
                                            backend.entries.toggle(row.index)
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: Math.min(row.depth, 8) * 18
                                    text: row.isDir ? row.name + "/" : row.name
                                    textFormat: Text.PlainText
                                    font.bold: row.isDir
                                    color: row.isDir ? theme.accent : theme.foreground
                                    elide: Text.ElideMiddle
                                }
                                Label {
                                    visible: !row.isDir
                                    text: win.size(row.size)
                                    color: win.muted
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            visible: list.count === 0
                            text: qsTr("This archive is empty.")
                            color: win.muted
                        }
                    }

                    // What's happening, and what can be done next.
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 68
                        color: theme.colors.lighter_background || theme.colors.selection

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 24
                            anchors.rightMargin: 16
                            spacing: 12

                            BusyIndicator {
                                Layout.preferredWidth: 32
                                Layout.preferredHeight: 32
                                visible: backend.state === Backend.Extracting
                                running: visible
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                Label {
                                    objectName: "status"
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    elide: Text.ElideMiddle
                                    color: backend.problem !== Backend.NoProblem ? (theme.colors.red || theme.foreground)
                                         : backend.state === Backend.Done ? (theme.colors.green || theme.foreground)
                                         : theme.foreground
                                    text: {
                                        if (backend.problem !== Backend.NoProblem)
                                            return win.problemText()
                                        switch (backend.state) {
                                        case Backend.Extracting:
                                            return qsTr("Extracting…")
                                        case Backend.Done:
                                            return qsTr("Extracted to %1").arg(backend.extractedName)
                                        default:
                                            return backend.entries.markedCount > 0
                                                ? qsTr("%Ln marked", "", backend.entries.markedCount)
                                                : qsTr("Extracts next to the archive")
                                        }
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    visible: text !== ""
                                    text: win.problemDetail
                                    textFormat: Text.PlainText
                                    color: win.muted
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                            }

                            BarButton {
                                visible: backend.state === Backend.Extracting
                                text: qsTr("Cancel")
                                onClicked: backend.cancel()
                            }
                            BarButton {
                                visible: backend.state === Backend.Done
                                text: qsTr("Show folder")
                                highlighted: true
                                onClicked: backend.reveal()
                            }
                            BarButton {
                                objectName: "extractMarked"
                                visible: backend.state !== Backend.Extracting
                                enabled: win.canExtract && backend.entries.markedCount > 0
                                text: qsTr("Extract marked")
                                onClicked: backend.extractMarked(list.currentIndex)
                            }
                            BarButton {
                                objectName: "extractAll"
                                visible: backend.state !== Backend.Extracting
                                enabled: win.canExtract
                                text: qsTr("Extract all")
                                highlighted: backend.state !== Backend.Done
                                onClicked: backend.extractAll()
                            }
                        }
                    }
                }
            }

            // The archive couldn't be opened.
            Item {
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 64, 520)
                    spacing: 12

                    Label {
                        objectName: "problem"
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: win.problemText()
                        color: theme.colors.red || theme.foreground
                        font.pixelSize: 20
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text !== ""
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: win.problemDetail
                        textFormat: Text.PlainText
                        color: win.muted
                    }
                    BarButton {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 12
                        text: qsTr("Open another…")
                        highlighted: true
                        onClicked: backend.pickArchive()
                    }
                }
            }
        }

        // An archive dropped anywhere on the window opens.
        DropArea {
            anchors.fill: parent
            enabled: backend.state !== Backend.Extracting
            onEntered: drag => drag.accepted = drag.hasUrls
            onDropped: drop => {
                if (drop.hasUrls)
                    backend.open(drop.urls[0].toString())
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Extract everything") },
                    { keys: "Enter", action: qsTr("Extract the marked entries, or the selected one") },
                    { keys: "X", action: qsTr("Mark or unmark the selected entry") },
                    { keys: "A", action: qsTr("Mark or unmark everything") },
                    { keys: "↑ ↓", action: qsTr("Move the selection") },
                    { keys: "S", action: qsTr("Show the extracted folder") },
                    { keys: "O", action: qsTr("Open another archive") },
                    { keys: "Esc", action: qsTr("Cancel extracting") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
