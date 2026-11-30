import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import SerialAssistant

// 串口/协议/缓存全部由C++持有；这里只组合EvolveUI控件与曲线视图。
Pane {
    id: root
    required property var theme
    required property var backend
    required property var serialBackend
    required property var settings
    required property var openUserManual
    property var device: null
    property bool inclinometerMode: false
    property int preferredQuantity: 1
    readonly property bool deviceActive: device !== null && device.active
    objectName: "waveformPanel"
    padding: 14
    background: Rectangle { color: root.theme.primaryColor }
    SerialSettingsDialog {
        id: serialSettings
        parent: Overlay.overlay
        theme: root.theme
        serialBackend: root.serialBackend
        settings: root.settings
        inclinometerSession: root.inclinometerMode ? root.device : null
    }
    FileDialog {
        id: importDialog
        title: qsTr("导入ADXL355串口日志"); fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("文本日志 (*.txt *.log)"),qsTr("所有文件 (*)")]
        onAccepted: root.backend.loadLog(selectedFile)
    }
    FileDialog {
        id: csvDialog
        objectName: "plotCsvDialog"
        title: qsTr("导出当前曲线数据"); fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("CSV数据 (*.csv)")]; defaultSuffix: "csv"
        onAccepted: root.backend.exportCsv(selectedFile)
    }
    Connections {
        target: root.backend
        function onOperationFinished(success,message) { operation.text=message; operation.color=success?root.theme.successColor:root.theme.dangerColor }
    }
    component PanelButton: EButton {
        implicitWidth: 86
        implicitHeight: 34
        pillRadius: 8
    }

    component AxisToggle: CheckBox {
        id: axis
        required property var theme
        required property color traceColor
        implicitWidth: 38
        implicitHeight: 30
        padding: 0
        indicator: null
        contentItem: Label {
            text: axis.text
            color: axis.checked ? axis.traceColor : axis.theme.mutedTextColor
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.bold: true
        }
        background: Rectangle {
            radius: 7
            color: axis.checked ? Qt.tint(axis.theme.secondaryColor,
                          Qt.rgba(axis.traceColor.r, axis.traceColor.g, axis.traceColor.b, axis.theme.isDark ? 0.18 : 0.10))
                                : axis.theme.secondaryColor
            border.color: axis.activeFocus || axis.checked ? axis.traceColor : axis.theme.borderColor
        }
    }

    contentItem: ColumnLayout {
        spacing: 10

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: connectionRow.implicitHeight + 20
            radius: 10
            color: root.theme.secondaryColor
            border.color: root.theme.borderColor

            RowLayout {
                id: connectionRow
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Rectangle {
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    radius: 4
                    color: root.serialBackend.isOpen ? root.theme.successColor : root.theme.mutedTextColor
                }
                Label { text: qsTr("RS485"); color: root.theme.textColor; font.bold: true }
                EDropdown {
                    theme: root.theme
                    Layout.preferredWidth: 210
                    Layout.preferredHeight: 34
                    model: root.serialBackend.ports.length ? root.serialBackend.ports : [qsTr("无可用端口")]
                    selectedValue: root.serialBackend.portName
                    enabled: !root.serialBackend.isOpen && !root.serialBackend.transferActive
                    onValueSelected: value => root.serialBackend.portName = value
                }
                Label {
                    text: qsTr("%1 bps · 8N1").arg(root.serialBackend.baudRate)
                    color: root.theme.mutedTextColor
                    font.pixelSize: 12
                }
                PanelButton {
                    objectName: "plotOpenPort"
                    theme: root.theme
                    primary: !root.serialBackend.isOpen
                    text: root.serialBackend.isOpen ? qsTr("关闭串口") : qsTr("打开串口")
                    enabled: (!root.serialBackend.transferActive || root.deviceActive)
                             && (root.serialBackend.isOpen || root.serialBackend.portName.length > 0)
                    onClicked: {
                        if (root.serialBackend.isOpen) {
                            root.serialBackend.closePort()
                        } else {
                            root.serialBackend.dataBits = 8
                            root.serialBackend.parity = 0
                            root.serialBackend.stopBits = 1
                            root.serialBackend.flowControl = 0
                            root.serialBackend.openPort()
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                PanelButton {
                    objectName: "plotSerialSettings"
                    theme: root.theme
                    text: qsTr("串口设置")
                    onClicked: serialSettings.open()
                }
                PanelButton {
                    objectName: "plotProtocol"
                    theme: root.theme
                    text: qsTr("协议解析")
                    Accessible.name: qsTr("协议解析 · 打开用户手册")
                    onClicked: {
                        if (!root.openUserManual()) {
                            operation.text = qsTr("无法打开用户手册。请确认便携目录中的 user-manual.docx 和系统的 Word 或 WPS 文件关联。")
                            operation.color = root.theme.dangerColor
                        }
                    }
                }
            }
        }

        DeviceControlPanel {
            visible: !root.inclinometerMode && root.device !== null && root.serialBackend.isOpen
            Layout.fillWidth: true
            theme: root.theme
            serialBackend: root.serialBackend
            device: root.inclinometerMode ? null : root.device
        }

        Loader {
            visible: root.inclinometerMode && root.serialBackend.isOpen
            Layout.fillWidth: true
            Layout.preferredHeight: item ? item.implicitHeight : 0
            Component.onCompleted: {
                if (root.inclinometerMode)
                    setSource(Qt.resolvedUrl("InclinometerControlPanel.qml"),
                              {theme: root.theme, serialBackend: root.serialBackend, device: root.device})
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 300
            radius: 10
            color: root.theme.secondaryColor
            border.color: root.theme.borderColor

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    RowLayout {
                        spacing: 4
                        AxisToggle { id: xAxis; objectName: "plotX"; theme: root.theme; text: "X"; checked: true; traceColor: "#4285EF" }
                        AxisToggle { id: yAxis; objectName: "plotY"; theme: root.theme; text: "Y"; checked: true; traceColor: "#16A085" }
                        AxisToggle { id: zAxis; objectName: "plotZ"; theme: root.theme; text: "Z"; checked: true; traceColor: "#E78A28" }
                    }
                    CheckBox {
                        id: stackedCheck
                        objectName: "plotStacked"
                        text: qsTr("分轴量程")
                        checked: true
                        palette.windowText: root.theme.textColor
                    }
                    CheckBox {
                        id: raw
                        objectName: "plotRaw"
                        visible: !root.inclinometerMode
                        text: qsTr("原始计数")
                        palette.windowText: root.theme.textColor
                    }
                    EDropdown {
                        id: quantity
                        visible: root.inclinometerMode
                        theme: root.theme
                        Layout.preferredWidth: 118
                        Layout.preferredHeight: 34
                        model: [
                            {text: qsTr("倾角 °"), value: 1},
                            {text: qsTr("加速度 mg"), value: 2}
                        ].filter(item => !root.backend.fields || (root.backend.fields & item.value))
                        selectedValue: model.some(item => item.value === root.preferredQuantity)
                                       ? root.preferredQuantity : model[0].value
                        onValueSelected: v => root.preferredQuantity = v
                    }
                    Label { text: qsTr("窗口"); color: root.theme.mutedTextColor }
                    EDropdown {
                        id: span
                        theme: root.theme
                        Layout.preferredWidth: 72
                        Layout.preferredHeight: 34
                        model: [5,10,30,60,root.backend.historySeconds]
                        selectedValue: 10
                        onValueSelected: value => {
                            selectedValue = value
                            chart.timeWindow = Number(value)
                        }
                    }
                    Label {
                        text: chart.timeWindow === Number(span.selectedValue) ? qsTr("秒")
                              : qsTr("秒 · 当前 %1 秒").arg(chart.timeWindow.toFixed(3))
                        color: root.theme.mutedTextColor
                        font.pixelSize: 12
                    }
                    Item { Layout.fillWidth: true }
                    PanelButton {
                        objectName: "plotPause"
                        theme: root.theme
                        text: root.backend.paused ? qsTr("继续曲线") : qsTr("暂停曲线")
                        onClicked: root.backend.paused = !root.backend.paused
                    }
                    PanelButton {
                        objectName: "plotClear"
                        theme: root.theme
                        implicitWidth: 64
                        text: qsTr("清空")
                        onClicked: root.backend.clear()
                    }
                    Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 22; color: root.theme.borderColor }
                    PanelButton {
                        objectName: "plotImport"
                        visible: !root.inclinometerMode
                        theme: root.theme
                        text: qsTr("导入日志")
                        enabled: !root.serialBackend.isOpen && !root.serialBackend.transferActive
                        onClicked: importDialog.open()
                    }
                    PanelButton {
                        objectName: "plotExport"
                        theme: root.theme
                        text: qsTr("导出 CSV")
                        enabled: root.backend.pointCount > 0
                        onClicked: {
                            csvDialog.currentFolder = root.settings.csvDirectory
                            csvDialog.open()
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 230
                    radius: 8
                    color: root.theme.elevatedColor
                    border.color: root.theme.borderColor
                    AccelPlot {
                        id: chart
                        objectName: "accelPlot"
                        anchors.fill: parent
                        anchors.margins: 8
                        controller: root.backend
                        stacked: stackedCheck.checked
                        rawValues: raw.checked
                        channel: root.inclinometerMode && quantity.currentIndex >= 0
                                 ? Number(quantity.valueForIndex(quantity.currentIndex)) : (root.inclinometerMode ? 1 : 0)
                        axisMask: (xAxis.checked ? 1 : 0) | (yAxis.checked ? 2 : 0) | (zAxis.checked ? 4 : 0)
                        textColor: root.theme.textColor
                        gridColor: root.theme.borderColor
                    }
                }

                RowLayout {
                    visible: root.backend.paused
                    Layout.fillWidth: true
                    Label { text: qsTr("最早"); color: root.theme.mutedTextColor }
                    Slider {
                        objectName: "plotHistorySlider"
                        Layout.fillWidth: true
                        enabled: chart.canPan
                        from: 0
                        to: 1
                        value: chart.historyPosition
                        palette.highlight: root.theme.focusColor
                        palette.mid: root.theme.borderColor
                        Accessible.name: qsTr("暂停波形时间位置")
                        onMoved: chart.historyPosition = value
                    }
                    Label { text: qsTr("最新"); color: root.theme.mutedTextColor }
                    Label {
                        color: root.theme.textColor
                        text: chart.canPan
                              ? qsTr("%1–%2 秒").arg(chart.windowStart.toFixed(2))
                                                .arg((chart.windowStart + chart.timeWindow).toFixed(2))
                              : qsTr("缓存未超过当前窗口")
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Label {
                id: acquisitionStatus
                Layout.fillWidth: true
                textFormat: Text.PlainText
                elide: Text.ElideRight
                text: root.serialBackend.errorText.length ? root.serialBackend.errorText
                      : root.deviceActive ? root.device.status
                      : root.inclinometerMode && !root.backend.pointCount
                          ? (root.serialBackend.isOpen ? qsTr("启用协议后读取设备配置") : qsTr("等待连接倾角仪"))
                          : root.backend.status
                color: root.serialBackend.errorText.length || root.backend.deviceError
                       ? root.theme.dangerColor : root.theme.textColor
                HoverHandler { id: statusHover }
                ToolTip.visible: statusHover.hovered && acquisitionStatus.truncated
                ToolTip.text: acquisitionStatus.text
            }
            Label {
                visible: root.deviceActive && root.backend.pointCount > 0
                text: root.backend.status
                color: root.theme.mutedTextColor
                font.pixelSize: 12
            }
            Label {
                color: root.theme.mutedTextColor
                font.pixelSize: 12
                text: (root.inclinometerMode
                    ? qsTr("缓存 %1 秒 / %2 点　接收 %3　估计缺样 %4　坏帧 %5　重复 %6")
                    : qsTr("缓存 %1 秒 / %2 点　接收 %3　缺号 %4　坏帧 %5　重复 %6"))
                    .arg(root.backend.bufferSeconds.toFixed(2)).arg(root.backend.pointCount)
                    .arg(root.backend.received).arg(root.backend.missing).arg(root.backend.invalid).arg(root.backend.duplicates)
            }
        }
        Label {
            id: operation
            Layout.fillWidth: true
            textFormat: Text.PlainText
            visible: text.length > 0 && text !== acquisitionStatus.text
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            color: root.theme.mutedTextColor
            font.pixelSize: 11
            text: qsTr("悬停读数 · 滚轮缩放 · 暂停后拖动时间滑杆")
        }
    }
}
