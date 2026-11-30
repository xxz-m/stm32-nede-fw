import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import SerialAssistant

// 表现层只转发操作，握手和重传由 C++ 后端维护。
EPaneCard {
    id: root
    required property var transfer
    property bool portOpen: false
    signal chooseFile()

    RowLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Label {
                objectName: "ymodemFileLabel"
                Layout.fillWidth: true
                text: root.transfer.fileName.length > 0
                      ? qsTr("YMODEM · %1 (%2 B)").arg(root.transfer.fileName).arg(root.transfer.totalBytes)
                      : qsTr("YMODEM 文件发送 · 请先选择文件")
                color: root.theme.textColor
                elide: Text.ElideMiddle
                font.bold: true
            }
            ProgressBar {
                objectName: "ymodemProgress"
                Layout.fillWidth: true
                from: 0; to: 1
                value: root.transfer.progress
            }
            Label {
                objectName: "ymodemStatusLabel"
                Layout.fillWidth: true
                text: qsTr("%1 · %2/%3 B · 重传 %4")
                      .arg(root.transfer.statusText).arg(root.transfer.sentBytes)
                      .arg(root.transfer.totalBytes).arg(root.transfer.retryCount)
                color: root.transfer.errorText.length > 0 ? "#D45353" : root.theme.mutedTextColor
                elide: Text.ElideRight
                font.pixelSize: 12
            }
        }
        ColumnLayout {
            CheckBox {
                objectName: "firmwareModeCheck"
                text: qsTr("本项目固件升级")
                checked: root.transfer.firmwareMode
                enabled: !root.transfer.active
                onToggled: root.transfer.firmwareMode = checked
            }
            ComboBox {
                objectName: "ymodemBlockSize"
                Layout.preferredWidth: 100
                model: ["1K 块", "128B 块"]
                currentIndex: root.transfer.blockSize === 128 ? 1 : 0
                enabled: !root.transfer.active
                onActivated: index => root.transfer.blockSize = index === 1 ? 128 : 1024
            }
        }
        EButton {
            objectName: "ymodemChooseButton"
            theme: root.theme
            text: qsTr("选择文件")
            iconName: "folder_open"
            enabled: !root.transfer.active
            onClicked: root.chooseFile()
        }
        EButton {
            objectName: "ymodemStartButton"
            theme: root.theme
            text: root.transfer.active ? qsTr("取消") : (root.transfer.firmwareMode ? qsTr("开始升级") : qsTr("YMODEM 发送"))
            primary: true
            enabled: root.transfer.active || (root.portOpen && root.transfer.fileName.length > 0)
            onClicked: {
                if (root.transfer.active) root.transfer.cancel()
                else root.transfer.start()
            }
        }
    }
}
