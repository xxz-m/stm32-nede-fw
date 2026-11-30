/** @file accel_plot.h
 * @brief 三轴曲线绘制：仅消费后端快照，不持有串口或解析状态。
 */
#pragma once
#include "accel_controller.h"
#include <QQuickPaintedItem>
#include <QPointer>
#include <QColor>
#include <QtQml/qqmlregistration.h>
#include <optional>
#include <vector>

class AccelPlot : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(AccelController* controller READ controller WRITE setController NOTIFY controllerChanged)
    Q_PROPERTY(double timeWindow READ timeWindow WRITE setTimeWindow NOTIFY appearanceChanged)
    Q_PROPERTY(double historyPosition READ historyPosition WRITE setHistoryPosition NOTIFY viewChanged)
    Q_PROPERTY(bool canPan READ canPan NOTIFY viewChanged)
    Q_PROPERTY(double windowStart READ windowStart NOTIFY viewChanged)
    Q_PROPERTY(bool stacked READ stacked WRITE setStacked NOTIFY appearanceChanged)
    Q_PROPERTY(bool rawValues READ rawValues WRITE setRawValues NOTIFY appearanceChanged)
    Q_PROPERTY(int channel READ channel WRITE setChannel NOTIFY appearanceChanged)
    Q_PROPERTY(int axisMask READ axisMask WRITE setAxisMask NOTIFY appearanceChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY appearanceChanged)
    Q_PROPERTY(QColor gridColor READ gridColor WRITE setGridColor NOTIFY appearanceChanged)
public:
    explicit AccelPlot(QQuickItem *parent=nullptr);
    void paint(QPainter *painter) override;
    AccelController* controller() const { return m_controller; }
    void setController(AccelController *controller);
    double timeWindow() const { return m_window; }
    /** @brief 暂停时的相对浏览位置，0 为最早窗口，1 为最新窗口。 */
    double historyPosition() const { return m_historyPosition; }
    bool canPan() const;
    /** @brief 当前视口左端的设备相对时间，单位秒。 */
    double windowStart() const;
    bool stacked() const { return m_stacked; }
    bool rawValues() const { return m_raw; }
    int channel() const { return m_channel; }
    int axisMask() const { return m_mask; }
    QColor textColor() const { return m_text; }
    QColor gridColor() const { return m_grid; }
    void setTimeWindow(double value);
    void setHistoryPosition(double position);
    void setStacked(bool value);
    void setRawValues(bool value);
    void setChannel(int channel);
    void setAxisMask(int value);
    void setTextColor(QColor value);
    void setGridColor(QColor value);
signals:
    void controllerChanged();
    void appearanceChanged();
    void viewChanged();
protected:
    void hoverEnterEvent(QHoverEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
private:
    void capture();
    QRectF panelPlot(int panel, int panels) const;
    double earliestWindowStart() const;
    double latestWindowStart() const;
    QPointer<AccelController> m_controller;
    std::vector<AccelSample> m_snapshot;
    std::optional<QPointF> m_hoverPosition;
    double m_window=10;
    double m_selectedWindow=10; /**< 恢复实时后使用的窗口预设，单位秒。 */
    double m_historyPosition=1.0;
    bool m_stacked=true,m_raw=false;
    int m_mask=7;
    int m_channel=0;
    QColor m_text=QColor("#18202A"),m_grid=QColor("#DCE2EA");
};
