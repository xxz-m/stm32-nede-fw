// MapCard — 设备位置地图
// 数据来源：ConsoleController 从 MQTT 上报报文里抽出的 WGS-84 坐标与轨迹。
// 外观沿用 EPaneCard（圆角 12、36 高标题栏 + 分隔线），地图本体放进带边框的内嵌面板，
// 与接收区、发送区的"内嵌面板"处理保持一致。
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtLocation
import QtPositioning
import SerialAssistant

EPaneCard {
    id: root

    required property var consoleBackend
    /** 本地瓦片代理地址，形如 http://127.0.0.1:53421/。 */
    required property string tileUrl
    /** 视野是否跟随设备；拖动底图后不再自动回拉，点定位按钮恢复。 */
    property bool followDevice: true

    title: qsTr("设备位置")
    badge: root.consoleBackend.hasPosition
           ? qsTr("%1, %2").arg(root.consoleBackend.lastLon.toFixed(5)).arg(root.consoleBackend.lastLat.toFixed(5))
           : qsTr("等待定位")

    /** 无定位时的兜底视野：设备所在区域，避免开局看到一片空白。 */
    readonly property var fallbackCenter: QtPositioning.coordinate(31.94, 119.95)

    /** 把视野移到设备当前位置；未开启跟随时不动。 */
    function snapToDevice() {
        if (!root.followDevice || !root.consoleBackend.hasPosition)
            return
        deviceMap.center = QtPositioning.coordinate(root.consoleBackend.mapLat, root.consoleBackend.mapLon)
    }

    function buildTrackPath() {
        const points = root.consoleBackend.mapTrackPoints
        const path = []
        if (!points)
            return path
        for (let index = 0; index < points.length; ++index)
            path.push(QtPositioning.coordinate(points[index].lat, points[index].lon))
        return path
    }

    Item {
        anchors.fill: parent
        anchors.margins: 10

        Rectangle {
            id: mapFrame
            anchors.fill: parent
            radius: 8
            color: root.theme.isDark ? "#1D2128" : "#FBFCFE"
            border.width: 1
            border.color: root.theme.borderColor
            clip: true

            Map {
                id: deviceMap
                anchors.fill: parent
                anchors.margins: 1
                /* Plugin 不是可视化元素，必须内联在 Map 里；放到 EPaneCard 外层会被默认属性
                 * （只接受 QQuickItem）拒绝。底图走本地代理转发的高德瓦片：外层 OSM 公共瓦片
                 * 在国内拉不动，而高德是查询串格式，由 TileProxy 负责 z/x/y.png 的转换。 */
                plugin: Plugin {
                    name: "osm"
                    PluginParameter { name: "osm.mapping.custom.host"; value: root.tileUrl }
                    PluginParameter { name: "osm.mapping.providersrepository.disabled"; value: true }
                    PluginParameter { name: "osm.useragent"; value: "SerialAssistant/0.3" }
                }
                // 指定 custom.host 后必须选 CustomMap 类型，它固定是 supportedMapTypes 的最后一项。
                activeMapType: supportedMapTypes[supportedMapTypes.length - 1]
                zoomLevel: 13
                copyrightsVisible: true
                /* 初始视野用常量，之后按需跟随：若把 center 直接绑定到设备坐标，
                 * 用户拖动底图会在下一次上报时被拉回，等于无法自由浏览。 */
                center: root.fallbackCenter
                Component.onCompleted: root.snapToDevice()
                Connections {
                    target: root.consoleBackend
                    function onPositionChanged() { root.snapToDevice() }
                }

                MapPolyline {
                    line.width: 3
                    line.color: root.theme.focusColor
                    path: root.buildTrackPath()
                }

                MapQuickItem {
                    anchorPoint.x: marker.width / 2
                    anchorPoint.y: marker.height / 2
                    coordinate: deviceMap.center
                    sourceItem: Item {
                        id: marker
                        width: 26
                        height: 26
                        Rectangle {
                            anchors.fill: parent
                            radius: parent.width / 2
                            color: Qt.rgba(root.theme.focusColor.r, root.theme.focusColor.g,
                                           root.theme.focusColor.b, 0.25)
                        }
                        Rectangle {
                            anchors.centerIn: parent
                            width: 11
                            height: 11
                            radius: width / 2
                            color: root.theme.focusColor
                            border.width: 2
                            border.color: "white"
                        }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: !root.consoleBackend.hasPosition
                text: qsTr("等待设备上报坐标…")
                color: root.theme.mutedTextColor
                font.pixelSize: 12
            }

            // 缩放与定位按钮浮在右下角
            ColumnLayout {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 10
                spacing: 6

                EButton {
                    theme: root.theme
                    text: ""
                    iconName: "add"
                    Layout.preferredWidth: 34
                    Layout.preferredHeight: 34
                    enabled: deviceMap.zoomLevel < deviceMap.maximumZoomLevel
                    onClicked: deviceMap.zoomLevel = Math.min(deviceMap.maximumZoomLevel, deviceMap.zoomLevel + 1)
                }
                EButton {
                    theme: root.theme
                    text: ""
                    iconName: "remove"
                    Layout.preferredWidth: 34
                    Layout.preferredHeight: 34
                    enabled: deviceMap.zoomLevel > deviceMap.minimumZoomLevel
                    onClicked: deviceMap.zoomLevel = Math.max(deviceMap.minimumZoomLevel, deviceMap.zoomLevel - 1)
                }
                EButton {
                    theme: root.theme
                    text: ""
                    iconName: "my_location"
                    Layout.preferredWidth: 34
                    Layout.preferredHeight: 34
                    onClicked: {
                        root.followDevice = true
                        root.snapToDevice()
                    }
                }
            }

            // 右上角浮层：轨迹点数 + 清轨迹
            RowLayout {
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 10
                spacing: 8

                Rectangle {
                    Layout.preferredHeight: 26
                    Layout.preferredWidth: trackLabel.implicitWidth + 18
                    radius: 13
                    color: Qt.rgba(root.theme.secondaryColor.r, root.theme.secondaryColor.g,
                                   root.theme.secondaryColor.b, 0.88)
                    border.width: 1
                    border.color: root.theme.borderColor
                    Text {
                        id: trackLabel
                        anchors.centerIn: parent
                        text: qsTr("轨迹 %1 点").arg(root.consoleBackend.trackPoints.length)
                        color: root.theme.mutedTextColor
                        font.pixelSize: 10
                    }
                }

                EButton {
                    theme: root.theme
                    text: qsTr("清轨迹")
                    iconName: "restart_alt"
                    Layout.preferredWidth: 96
                    Layout.preferredHeight: 30
                    enabled: root.consoleBackend.trackPoints.length > 0
                    onClicked: root.consoleBackend.clearTrack()
                }
            }
        }
    }
}
