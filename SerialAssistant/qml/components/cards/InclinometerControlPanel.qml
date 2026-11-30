import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import SerialAssistant

Pane {
    id: root
    required property var theme
    required property var serialBackend
    required property var device
    objectName: "inclinometerControlPanel"
    padding: 10
    implicitHeight: fields.implicitHeight + topPadding + bottomPadding
    background: Rectangle {
        radius: 10; color: root.theme.secondaryColor; border.color: root.theme.borderColor
    }
    component ControlButton: EButton { implicitHeight: 34; implicitWidth: 86; pillRadius: 8 }
    component Picker: EDropdown { implicitHeight: 34 }
    component Field: EInput { implicitHeight: 34 }

    contentItem: ColumnLayout {
        id: fields
        spacing: 7
        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("倾角仪"); color: root.theme.textColor; font.bold: true }
            ControlButton {
                objectName: "inclEnable"
                theme: root.theme
                text: root.device.active ? qsTr("退出协议") : qsTr("启用协议")
                enabled: root.device.active ? root.device.canRead
                    : root.serialBackend.isOpen && !root.serialBackend.transferActive
                    && (!target.text.length || target.acceptableInput)
                onClicked: root.device.active ? root.device.disable()
                    : root.device.enable(target.text.length ? Number(target.text) : 0)
            }
            Field {
                id: target
                theme: root.theme
                Layout.preferredWidth: 105
                placeholderText: qsTr("地址，空用 255")
                validator: IntValidator { bottom: 1; top: 255 }
            }
            ControlButton {
                objectName: "inclRead"
                theme: root.theme
                text: target.text.length ? qsTr("读取配置") : qsTr("单机发现")
                enabled: root.device.canRead && (!target.text.length || target.acceptableInput)
                onClicked: root.device.readConfig(target.text.length ? Number(target.text) : 0)
            }
            ControlButton {
                objectName: "inclStop"
                theme: root.theme
                text: qsTr("停止采集")
                enabled: root.device.canStop
                onClicked: root.device.stopCapture()
            }
            Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: root.theme.mutedTextColor
                text: root.device.ready
                    ? qsTr("地址 %1 · %2 bps · 模式 %3 · 低通 %4")
                        .arg(root.device.address).arg([9600,115200,256000,460800][root.device.baudCode])
                        .arg([0,2,4,8].indexOf(root.device.modeCode)+1)
                        .arg(root.device.lowPass ? [0,5,10,15,20,30,40][root.device.lowPass]+" Hz" : qsTr("芯片低通"))
                    : root.device.status
            }
        }

        RowLayout {
            visible: root.device.active
            enabled: root.device.ready
            Layout.fillWidth: true
            Label { text: qsTr("写配置"); color: root.theme.textColor }
            Picker {
                id: configField
                theme: root.theme
                Layout.preferredWidth: 122
                model: [{text: qsTr("地址 · 单机"), value: 0}, {text: qsTr("波特率"), value: 1},
                        {text: qsTr("测量模式"), value: 2}, {text: qsTr("整机低通"), value: 3}]
                selectedValue: 0
                onValueSelected: v => { selectedValue = v; configValue.selectedValue = undefined }
            }
            Field {
                id: newAddress
                theme: root.theme
                visible: configField.selectedValue === 0
                Layout.preferredWidth: 118
                placeholderText: qsTr("新地址 1–255")
                validator: IntValidator { bottom: 1; top: 255 }
            }
            Picker {
                id: configValue
                theme: root.theme
                visible: configField.selectedValue !== 0
                Layout.preferredWidth: 155
                placeholderText: qsTr("选择新值")
                model: configField.selectedValue === 1 ? root.device.baudChoices
                    : configField.selectedValue === 2 ? root.device.modeChoices
                    : root.device.lowPassChoices(root.device.modeCode)
                onValueSelected: v => selectedValue = v
            }
            ControlButton {
                objectName: "inclWrite"
                theme: root.theme
                text: qsTr("写入并读回")
                enabled: configField.selectedValue === 0 ? newAddress.acceptableInput
                                                         : configValue.currentIndex >= 0
                onClicked: root.device.writeConfig(configField.selectedValue,
                    configField.selectedValue === 0 ? Number(newAddress.text) : Number(configValue.selectedValue))
            }
            Item { Layout.fillWidth: true }
        }

        RowLayout {
            visible: root.device.active
            enabled: root.device.ready
            Layout.fillWidth: true
            Picker {
                id: captureMode
                theme: root.theme
                Layout.preferredWidth: 86
                model: [{text: qsTr("问询"), value: 0}, {text: qsTr("持续"), value: 1},
                        {text: qsTr("监听"), value: 2}]
                selectedValue: 0
                onValueSelected: v => selectedValue = v
            }
            Label { text: qsTr("采样率 Hz"); color: root.theme.textColor }
            Field {
                id: rate
                theme: root.theme
                Layout.preferredWidth: 67
                text: "500"
                validator: IntValidator { bottom: 1; top: 2000 }
            }
            Label { text: qsTr("每帧组数"); color: root.theme.textColor }
            Picker {
                id: groups
                theme: root.theme
                Layout.preferredWidth: 66
                model: [1,2,3,4,5,6,7,8,9,10,11,12,13]
                selectedValue: 8
                onValueSelected: v => selectedValue = v
            }
            Label {
                visible: captureMode.selectedValue !== 1
                text: captureMode.selectedValue === 2 ? qsTr("触发后组数") : qsTr("总组数")
                color: root.theme.textColor
            }
            Field {
                id: total
                theme: root.theme
                visible: captureMode.selectedValue !== 1
                Layout.preferredWidth: 98
                text: "2000"
                validator: RegularExpressionValidator { regularExpression: /[0-9]{1,10}/ }
            }
            ControlButton {
                objectName: "inclCapture"
                theme: root.theme
                primary: true
                text: captureMode.selectedValue === 2 ? qsTr("布防监听") : qsTr("开始采集")
                enabled: root.device.ready && rate.acceptableInput
                    && Number(rate.text) <= root.device.limit(root.device.baudCode, groups.selectedValue, maskRow.mask)
                    && (captureMode.selectedValue === 1 || (total.acceptableInput
                        && Number(total.text) <= 4294967295 && (captureMode.selectedValue === 2 || Number(total.text) > 0)))
                    && (captureMode.selectedValue !== 2 || (monitor.axisMask > 0
                        && threshold.acceptableInput && hits.acceptableInput))
                onClicked: root.device.start(captureMode.selectedValue, Number(rate.text),
                    captureMode.selectedValue === 1 ? "0" : total.text, groups.selectedValue, maskRow.mask,
                    trigger.selectedValue, monitor.axisMask, Number(threshold.text), Number(hits.text))
            }
            Label {
                Layout.fillWidth: true
                color: root.theme.mutedTextColor
                text: root.device.ready ? qsTr("带宽上限 %1 Hz").arg(
                    root.device.limit(root.device.baudCode, groups.selectedValue, maskRow.mask)) : ""
            }
        }

        RowLayout {
            id: maskRow
            visible: root.device.active
            enabled: root.device.ready
            readonly property int mask: (angle.checked ? 1 : 0) | (acceleration.checked ? 2 : 0)
                                      | (temperature.checked ? 4 : 0) | (timestamp.checked ? 8 : 0)
            Label { text: qsTr("数据字段"); color: root.theme.textColor }
            CheckBox { id: angle; text: qsTr("三轴倾角"); checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: acceleration; text: qsTr("三轴加速度"); checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: temperature; text: qsTr("温度"); checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: timestamp; text: qsTr("时间戳"); checked: true; palette.windowText: root.theme.textColor }
        }

        RowLayout {
            id: monitor
            visible: root.device.active && captureMode.selectedValue === 2
            enabled: root.device.ready
            readonly property int axisMask: (x.checked ? 1 : 0) | (y.checked ? 2 : 0) | (z.checked ? 4 : 0)
            Picker {
                id: trigger
                theme: root.theme
                Layout.preferredWidth: 102
                model: [{text: qsTr("倾角触发"), value: 1}, {text: qsTr("加速度触发"), value: 2}]
                selectedValue: 1
                onValueSelected: v => selectedValue = v
            }
            CheckBox { id: x; text: "X"; checked: true; palette.windowText: root.theme.textColor }
            CheckBox { id: y; text: "Y"; palette.windowText: root.theme.textColor }
            CheckBox { id: z; text: "Z"; palette.windowText: root.theme.textColor }
            Label {
                text: trigger.selectedValue === 1 ? qsTr("阈值（0.01°）") : qsTr("阈值（0.1 mg）")
                color: root.theme.textColor
            }
            Field {
                id: threshold
                theme: root.theme
                Layout.preferredWidth: 70
                text: "200"
                validator: IntValidator { bottom: 1; top: 65535 }
            }
            Label { text: qsTr("连续组数"); color: root.theme.textColor }
            Field {
                id: hits
                theme: root.theme
                Layout.preferredWidth: 55
                text: "3"
                validator: IntValidator { bottom: 0; top: 255 }
            }
            Label { text: qsTr("触发后组数 0 为持续上报"); color: root.theme.mutedTextColor }
        }
    }
}
