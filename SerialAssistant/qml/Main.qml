import QtQuick
import QtQuick.Controls.Basic
import SerialAssistant

ApplicationWindow {
    id: window
    width: 1200
    height: 820
    minimumWidth: 1000
    minimumHeight: 700
    visible: true
    title: inclinometerBuild ? qsTr("SCL3300 · 三轴倾角仪") : qsTr("ADXL355 · 三轴实时波形")
    color: appTheme.primaryColor

    ETheme {
        id: appTheme
        isDark: settingsManager.themeMode === 1
        focusColor: settingsManager.accentColor
    }

    onClosing: serialController.closePort()

    WaveformPanel {
        anchors.fill: parent
        theme: appTheme
        backend: accelController
        serialBackend: serialController
        settings: settingsManager
        inclinometerMode: inclinometerBuild
        device: deviceSession
        openUserManual: () => userManualUrl.toString().length > 0 && Qt.openUrlExternally(userManualUrl)
    }
}
