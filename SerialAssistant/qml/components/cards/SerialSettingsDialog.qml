import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import SerialAssistant

Dialog {
    id: root
    required property var theme
    required property var serialBackend
    required property var settings
    property var inclinometerSession: null
    readonly property bool canChangeBaud: (!serialBackend.isOpen || inclinometerSession !== null)
        && (!serialBackend.transferActive || (inclinometerSession !== null
            && inclinometerSession.active && inclinometerSession.canRead))
    objectName: "serialSettingsDialog"
    title: qsTr("串口设置")
    modal: true
    anchors.centerIn: parent
    width: Math.min(580, parent ? parent.width - 40 : 580)
    padding: 16
    background: Rectangle {
        radius: 12
        color: root.theme.secondaryColor
        border.color: root.theme.borderColor
    }
    header: Label {
        text: root.title
        color: root.theme.textColor
        font.pixelSize: 17
        font.bold: true
        padding: 16
    }
    FolderDialog {
        id: folderDialog
        title: qsTr("选择 CSV 默认保存目录")
        onAccepted: root.settings.csvDirectory = selectedFolder
    }
    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("电脑端波特率"); color: root.theme.textColor }
            EDropdown {
                objectName: "serialSettingsBaud"
                theme: root.theme
                Layout.preferredWidth: 120
                model: [9600, 115200, 256000, 460800]
                selectedValue: root.serialBackend.baudRate
                enabled: root.canChangeBaud
                opacity: enabled ? 1 : 0.55
                onValueSelected: value => {
                    if (!root.canChangeBaud || value === root.serialBackend.baudRate)
                        return
                    const reopen = root.serialBackend.isOpen
                    const resumeProtocol = reopen && root.inclinometerSession.active
                    const address = resumeProtocol ? root.inclinometerSession.address : 0
                    root.serialBackend.baudRate = value
                    if (reopen) {
                        root.serialBackend.openPort()
                        if (resumeProtocol && root.serialBackend.isOpen)
                            root.inclinometerSession.enable(address)
                    }
                }
            }
            Label { text: qsTr("8N1 · 无流控"); color: root.theme.mutedTextColor }
            Item { Layout.fillWidth: true }
        }
        Label {
            Layout.fillWidth: true
            text: !root.serialBackend.isOpen ? qsTr("电脑端波特率应与设备当前波特率一致。")
                : root.inclinometerSession === null ? qsTr("关闭串口后可修改电脑端波特率。")
                : root.canChangeBaud ? qsTr("请选择设备当前波特率。修改后会自动重开串口，已启用的协议会重新握手。")
                : qsTr("请先停止采集，或等当前串口操作完成后再修改波特率。")
            color: root.theme.mutedTextColor
            wrapMode: Text.Wrap
        }
        Label { text: qsTr("CSV 默认保存目录"); color: root.theme.textColor }
        RowLayout {
            Layout.fillWidth: true
            EInput {
                theme: root.theme
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: true
                text: root.settings.csvDirectoryPath
            }
            EButton {
                theme: root.theme
                text: qsTr("选择目录")
                onClicked: {
                    folderDialog.currentFolder = root.settings.csvDirectory
                    folderDialog.open()
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            EButton {
                objectName: "serialSettingsClose"
                theme: root.theme
                text: qsTr("完成")
                onClicked: root.close()
            }
        }
    }
}
