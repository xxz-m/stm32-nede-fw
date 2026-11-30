import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import SerialAssistant

// 独立入口始终可见，升级流程仍由 C++ 控制器持有。
Dialog {
    id: root
    required property var theme
    required property var transfer
    required property var serialBackend
    signal chooseFile()
    objectName: "firmwareUpgradeDialog"
    title: qsTr("固件升级 / YMODEM")
    modal: true
    anchors.centerIn: parent
    width: Math.min(880, parent ? parent.width - 48 : 880)
    padding: 20
    closePolicy: transfer.active ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onOpened: {
        if (!transfer.active) transfer.firmwareMode = true
    }
    background: Rectangle {
        radius: 14
        color: root.theme.secondaryColor
        border.width: 1
        border.color: root.theme.borderColor
    }
    contentItem: ColumnLayout {
        spacing: 16
        Label {
            Layout.fillWidth: true
            text: qsTr("选择本项目的 .iap 固件包，然后开始升级。设备没有响应时，可按 RESET 进入 Bootloader。")
            color: root.theme.textColor
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: root.serialBackend.isOpen
                      ? qsTr("已连接：%1 · %2 波特率").arg(root.serialBackend.portName).arg(root.serialBackend.baudRate)
                      : qsTr("当前串口：%1 · %2 波特率（尚未打开）").arg(root.serialBackend.portName || qsTr("未选择")).arg(root.serialBackend.baudRate)
                color: root.serialBackend.isOpen ? root.theme.successColor : root.theme.mutedTextColor
                wrapMode: Text.WordWrap
            }
            EButton {
                objectName: "upgradeOpenPortButton"
                theme: root.theme
                text: root.serialBackend.isOpen ? qsTr("串口已打开") : qsTr("打开串口")
                enabled: !root.serialBackend.isOpen && root.serialBackend.portName.length > 0 && !root.transfer.active
                onClicked: root.serialBackend.openPort()
            }
        }
        YmodemSendCard {
            objectName: "upgradeTransferCard"
            theme: root.theme
            transfer: root.transfer
            portOpen: root.serialBackend.isOpen
            Layout.fillWidth: true
            Layout.preferredHeight: 128
            onChooseFile: root.chooseFile()
        }
        Label {
            Layout.fillWidth: true
            text: root.transfer.firmwareMode
                  ? qsTr("项目升级会检查固件包并确认设备安装结果；传输进度到 100% 后，请继续等待最终状态。")
                  : qsTr("通用 YMODEM 发送需要设备先进入接收状态；发送成功不代表固件已完成安装。")
            color: root.theme.mutedTextColor
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }
        RowLayout {
            Item { Layout.fillWidth: true }
            EButton {
                objectName: "upgradeCloseButton"
                theme: root.theme
                text: qsTr("关闭")
                enabled: !root.transfer.active
                onClicked: root.close()
            }
        }
    }
}
