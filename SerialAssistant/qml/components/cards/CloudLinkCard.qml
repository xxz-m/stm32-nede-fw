// CloudLinkCard — 云端 MQTT 连接卡
// 视觉沿用主界面「串口连接」卡的规格：圆角 14、secondaryColor、1px 边框、内边距 16、行间距 10。
// 字段与按钮高度 38，和串口卡保持一致；状态用 20 高的胶囊标签。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import SerialAssistant

Rectangle {
    id: root

    required property var theme
    required property var backend      // MqttController
    required property var settings     // SettingsManager

    radius: 14
    color: root.theme.secondaryColor
    border.width: 1
    border.color: root.theme.borderColor

    readonly property color stateColor: root.backend.connected ? root.theme.successColor
                                                               : root.theme.mutedTextColor
    readonly property bool hasError: root.backend.errorText.length > 0

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 10

        // 标题行：卡片名 + 连接状态胶囊 + 服务端合并信息
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Text {
                text: qsTr("云端连接")
                color: root.theme.textColor
                font.pixelSize: 14
                font.bold: true
            }

            Rectangle {
                Layout.preferredHeight: 20
                Layout.preferredWidth: stateBadge.implicitWidth + 18
                radius: 10
                color: root.theme.elevatedColor
                Text {
                    id: stateBadge
                    anchors.centerIn: parent
                    text: root.backend.connected ? qsTr("MQTT 已连接") : qsTr("MQTT 未连接")
                    color: root.stateColor
                    font.pixelSize: 10
                }
            }

            Item { Layout.fillWidth: true }

            Text {
                Layout.maximumWidth: 420
                text: qsTr("订阅 %1").arg(root.backend.topicFilter)
                color: root.theme.mutedTextColor
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        // 第一行：服务器 / 端口 / 客户端 ID
        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Text { text: qsTr("服务器"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.fillWidth: true
                Layout.minimumWidth: 180
                Layout.preferredHeight: 38
                placeholderText: qsTr("broker 域名或 IP")
                text: root.backend.host
                onEditingFinished: root.backend.host = text
            }

            Text { text: qsTr("端口"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 88
                Layout.preferredHeight: 38
                text: root.backend.port.toString()
                validator: IntValidator { bottom: 1; top: 65535 }
                onEditingFinished: root.backend.port = Number(text)
            }

            Text { text: qsTr("客户端 ID"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 220
                Layout.preferredHeight: 38
                text: root.backend.clientId
                onEditingFinished: root.backend.clientId = text
            }
        }

        // 第二行：产品 / 设备 / 账号 / 订阅过滤器
        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Text { text: qsTr("产品"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 150
                Layout.preferredHeight: 38
                text: root.backend.productId
                onEditingFinished: root.backend.productId = text
            }

            Text { text: qsTr("设备"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 170
                Layout.preferredHeight: 38
                text: root.backend.deviceId
                onEditingFinished: root.backend.deviceId = text
            }

            Text { text: qsTr("用户名"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 150
                Layout.preferredHeight: 38
                text: root.backend.username
                onEditingFinished: root.backend.username = text
            }

            Text { text: qsTr("密码"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.preferredWidth: 150
                Layout.preferredHeight: 38
                echoMode: TextInput.Password
                text: root.backend.password
                onEditingFinished: root.backend.password = text
            }

            Text { text: qsTr("订阅主题"); color: root.theme.mutedTextColor; font.pixelSize: 12 }
            EInput {
                theme: root.theme
                Layout.fillWidth: true
                Layout.minimumWidth: 160
                Layout.preferredHeight: 38
                text: root.backend.topicFilter
                onEditingFinished: root.backend.topicFilter = text
            }
        }

        // 第三行：动作与显示开关
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            EButton {
                theme: root.theme
                text: root.backend.connected ? qsTr("断开云端") : qsTr("连接云端")
                iconName: root.backend.connected ? "link_off" : "cloud_sync"
                primary: !root.backend.connected
                containerColor: root.backend.connected ? root.theme.dangerColor : root.theme.focusColor
                Layout.preferredWidth: 148
                Layout.preferredHeight: 38
                onClicked: root.backend.connected ? root.backend.disconnectBroker()
                                                  : root.backend.connectBroker()
            }

            EButton {
                theme: root.theme
                text: qsTr("恢复设备参数")
                iconName: "restart_alt"
                Layout.preferredWidth: 150
                Layout.preferredHeight: 38
                onClicked: root.backend.applyDevicePreset()
            }

            EOptRow {
                Layout.preferredWidth: 112
                theme: root.theme
                label: qsTr("自动重连")
                checked: root.settings.mqttAutoReconnect
                onCheckedChanged: root.settings.mqttAutoReconnect = checked
            }

            EOptRow {
                Layout.preferredWidth: 128
                theme: root.theme
                label: qsTr("原始 JSON")
                checked: root.settings.mqttShowRawJson
                onCheckedChanged: root.settings.mqttShowRawJson = checked
            }

            Item { Layout.fillWidth: true }

            Text {
                Layout.maximumWidth: 320
                text: root.hasError ? root.backend.errorText : root.backend.statusText
                color: root.hasError ? root.theme.dangerColor : root.theme.mutedTextColor
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
    }
}
