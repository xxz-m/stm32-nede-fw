import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import SerialAssistant

Pane {
    id: root
    required property var theme
    required property var serialBackend
    required property var device
    readonly property bool deviceActive: device !== null && device.active
    objectName: "deviceControlPanel"
    padding: 10
    implicitHeight: controls.implicitHeight + topPadding + bottomPadding
    background: Rectangle {
        radius: 10
        color: root.theme.secondaryColor
        border.color: root.theme.borderColor
    }
    component ControlButton: EButton {
        implicitWidth: 86
        implicitHeight: 34
        pillRadius: 8
    }
    component ControlPicker: EDropdown { implicitHeight: 34 }
    component ControlField: EInput { implicitHeight: 34 }

    contentItem: ColumnLayout {
        id: controls
        spacing: 7
        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("设备控制"); color: root.theme.textColor; font.bold: true }
            ControlButton {
                objectName: "vibrationEnable"
                theme: root.theme
                text: root.deviceActive ? qsTr("退出 V0.4") : qsTr("启用 V0.4")
                enabled: root.deviceActive ? root.device.canRead
                                           : root.serialBackend.isOpen && !root.serialBackend.transferActive
                onClicked: root.deviceActive ? root.device.disable() : root.device.enable()
            }
            ControlButton {
                objectName: "vibrationRead"
                implicitWidth: 114
                theme: root.theme
                text: qsTr("读取配置 · 单机")
                enabled: root.deviceActive && root.device.canRead
                onClicked: root.device.readConfig()
            }
            ControlButton {
                objectName: "vibrationReset"
                theme: root.theme
                text: qsTr("复位设备")
                enabled: root.device !== null && root.serialBackend.isOpen && root.device.canReset
                         && (root.deviceActive || !root.serialBackend.transferActive)
                onClicked: root.device.resetDevice()
            }
            Label {
                Layout.fillWidth: true
                color: root.theme.mutedTextColor
                elide: Text.ElideRight
                text: root.deviceActive && root.device.address
                      ? qsTr("地址 %1 · ±%2 g · 高通 %3 档").arg(root.device.address)
                          .arg(root.device.range).arg(root.device.hpf)
                      : qsTr("设备配置等待读取")
            }
            RowLayout {
                visible: root.deviceActive
                enabled: root.deviceActive && root.device.ready
                Label { text: qsTr("配置"); color: root.theme.textColor }
                ControlPicker {
                    id: configField
                    theme: root.theme
                    Layout.preferredWidth: 118
                    model: [{text: qsTr("地址 · 单机"), value: 0}, {text: qsTr("波特率"), value: 1},
                            {text: qsTr("量程"), value: 2}, {text: qsTr("高通档位"), value: 3}]
                    selectedValue: 0
                    onValueSelected: value => { selectedValue = value; configValue.selectedValue = undefined }
                }
                ControlField {
                    id: addressInput
                    theme: root.theme
                    Layout.preferredWidth: 88
                    visible: configField.selectedValue === 0
                    placeholderText: qsTr("1–255")
                    validator: IntValidator { bottom: 1; top: 255 }
                }
                ControlPicker {
                    id: configValue
                    theme: root.theme
                    Layout.preferredWidth: 100
                    visible: configField.selectedValue !== 0
                    placeholderText: qsTr("选择新值")
                    model: configField.selectedValue === 1 && root.device ? root.device.baudChoices
                          : configField.selectedValue === 2 ? [2, 4, 8] : [0, 1, 2, 3, 4, 5, 6]
                    onValueSelected: value => selectedValue = value
                }
                ControlButton {
                    objectName: "vibrationWrite"
                    theme: root.theme
                    implicitWidth: 62
                    text: qsTr("写入")
                    enabled: configField.selectedValue === 0 ? addressInput.acceptableInput
                                                              : configValue.selectedValue !== undefined
                    onClicked: root.device.writeConfig(configField.selectedValue,
                                configField.selectedValue === 0 ? Number(addressInput.text) : configValue.selectedValue)
                }
            }
        }
        RowLayout {
            visible: root.deviceActive
            Layout.fillWidth: true
            enabled: root.deviceActive && root.device.ready
            Label { text: qsTr("模式"); color: root.theme.textColor }
            ControlPicker {
                id: captureMode
                objectName: "vibrationMode"
                theme: root.theme
                Layout.preferredWidth: 86
                model: [{text: qsTr("问询"), value: 0},
                        {text: qsTr("持续"), value: 1},
                        {text: qsTr("监听"), value: 2}]
                selectedValue: 0
                onValueSelected: value => selectedValue = value
            }
            Label { text: qsTr("采样率 Hz"); color: root.theme.textColor }
            ControlPicker {
                id: captureRate
                theme: root.theme
                Layout.preferredWidth: 86
                model: root.device ? root.device.rates : []
                selectedValue: 500
                onValueSelected: value => selectedValue = value
            }
            Label { text: qsTr("每帧组数"); color: root.theme.textColor }
            ControlPicker {
                id: captureGroups
                theme: root.theme
                Layout.preferredWidth: 72
                model: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13]
                selectedValue: 4
                onValueSelected: value => selectedValue = value
            }
            Label { visible: captureMode.selectedValue === 0; text: qsTr("总组数"); color: root.theme.textColor }
            ControlField {
                id: captureTotal
                theme: root.theme
                visible: captureMode.selectedValue === 0
                Layout.preferredWidth: 110
                text: "2000"
                validator: RegularExpressionValidator { regularExpression: /[0-9]{1,10}/ }
            }
            ControlButton {
                objectName: "vibrationCapture"
                theme: root.theme
                primary: true
                text: captureMode.selectedValue === 2 ? qsTr("布防监听") : qsTr("开始采集")
                enabled: root.deviceActive && root.device.ready
                         && captureRate.selectedValue <= root.device.limit(root.device.baudCode, captureGroups.selectedValue)
                         && (captureMode.selectedValue !== 0 || (captureTotal.acceptableInput && Number(captureTotal.text) > 0))
                         && (captureMode.selectedValue !== 2 || (monitorOptions.axisMask !== 0
                             && thresholdInput.acceptableInput && hitsInput.acceptableInput && durationInput.acceptableInput))
                onClicked: {
                    if (captureMode.selectedValue === 2) {
                        root.device.startListening(captureRate.selectedValue, captureGroups.selectedValue,
                                                   monitorOptions.axisMask, Number(thresholdInput.text),
                                                   Number(hitsInput.text), Number(durationInput.text))
                    } else {
                        const total = captureMode.selectedValue === 1 ? "0" : captureTotal.text
                        root.device.startCapture(captureRate.selectedValue, total, captureGroups.selectedValue)
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                color: root.theme.mutedTextColor
                text: root.deviceActive && root.device.ready
                      ? qsTr("上限 %1 Hz").arg(root.device.limit(root.device.baudCode, captureGroups.selectedValue)) : ""
            }
        }
        RowLayout {
            id: monitorOptions
            readonly property int axisMask: (monitorX.checked ? 1 : 0)
                                           | (monitorY.checked ? 2 : 0)
                                           | (monitorZ.checked ? 4 : 0)
            visible: root.deviceActive && captureMode.selectedValue === 2
            enabled: root.deviceActive && root.device.ready
            Layout.fillWidth: true
            Label { text: qsTr("触发轴"); color: root.theme.textColor }
            CheckBox { id: monitorX; text: "X"; checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: monitorY; text: "Y"; checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: monitorZ; text: "Z"; checked: true; palette.windowText: root.theme.textColor }
            Label { text: qsTr("阈值 mg"); color: root.theme.textColor }
            ControlField {
                id: thresholdInput
                theme: root.theme
                Layout.preferredWidth: 72
                text: "100"
                validator: IntValidator { bottom: 1; top: 65535 }
            }
            Label { text: qsTr("连续组数"); color: root.theme.textColor }
            ControlField {
                id: hitsInput
                theme: root.theme
                Layout.preferredWidth: 55
                text: "0"
                validator: IntValidator { bottom: 0; top: 255 }
            }
            Label { text: qsTr("触发后采样秒数"); color: root.theme.textColor }
            ControlField {
                id: durationInput
                theme: root.theme
                Layout.preferredWidth: 72
                text: "0"
                validator: IntValidator { bottom: 0; top: 65535 }
            }
            Label {
                Layout.fillWidth: true
                color: root.theme.mutedTextColor
                text: qsTr("组数 0 为首次达标，时长 0 为持续采样")
                wrapMode: Text.Wrap
            }
        }
    }
}
