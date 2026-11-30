/** @file accel_plot.cpp
 * @brief QPainter实时折线、独立自动量程、设备时间横轴及缺号断线。
 */
#include "accel_plot.h"
#include <QHoverEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace {
constexpr double minimumZoomWindowSeconds = 0.05;
constexpr double zoomFactorPerStep = 0.8;

/** @brief 单个像素列保留首末点和峰谷，供逐列画线。 */
struct PixelColumn {
    int index = -1;
    QPointF first;
    QPointF last;
    double top = 0.0;
    double bottom = 0.0;

    void add(int column, QPointF point)
    {
        if (index != column) {
            index = column;
            first = point;
            top = bottom = point.y();
        }
        last = point;
        top = std::min(top,point.y());
        bottom = std::max(bottom,point.y());
    }

    void appendLines(std::vector<QLineF> &lines, QPointF previous, bool startsSegment) const
    {
        if (!startsSegment) {
            lines.emplace_back(previous,first);
        }
        if (top != bottom) {
            lines.emplace_back(first.x(),top,first.x(),bottom);
        }
    }
};

struct HoverSample {
    const AccelSample *sample = nullptr;
    int axis = 0;
    QPointF marker;
};

/** @brief 在鼠标所在像素列中选取离指针最近的真实样本。 */
HoverSample findHoverSample(std::vector<AccelSample>::const_iterator first,
                            std::vector<AccelSample>::const_iterator end,
                            const QList<int> &axes, const QRectF &plot,
                            const QPointF &cursor, double begin, double window,
                            double low, double high, bool raw, int channel)
{
    const double secondsPerPixel=window/plot.width();
    const double time=begin+(cursor.x()-plot.left())*secondsPerPixel;
    if (time<first->seconds-secondsPerPixel || time>std::prev(end)->seconds+secondsPerPixel) {
        return {};
    }
    const auto beforeTime=[](const AccelSample &sample,double value) { return sample.seconds<value; };
    const auto next=std::lower_bound(first,end,time,beforeTime);
    if (next!=first && next!=end && next->gap &&
        time>std::prev(next)->seconds+secondsPerPixel && time<next->seconds-secondsPerPixel) {
        return {}; // 丢样断线之间没有可读的值。
    }

    const double columnStart=begin+std::floor(cursor.x()-plot.left())*secondsPerPixel;
    auto candidate=std::lower_bound(first,end,columnStart,beforeTime);
    auto candidateEnd=std::lower_bound(candidate,end,columnStart+secondsPerPixel,beforeTime);
    if (candidate==candidateEnd) {
        // 低采样率的像素列可能没有样本，使用时间最近的一组。
        candidate=next;
        if (next==end || (next!=first && time-std::prev(next)->seconds<=next->seconds-time)) {
            candidate=std::prev(next);
        }
        candidateEnd=std::next(candidate);
    }

    HoverSample result;
    double bestDistance=std::numeric_limits<double>::infinity();
    for (;candidate!=candidateEnd;++candidate) {
        for (int axis:axes) {
            const double value=candidate->plotValue(axis, raw, channel);
            const double y=plot.bottom()-(value-low)/(high-low)*plot.height();
            const double x=plot.left()+std::floor((candidate->seconds-begin)/secondsPerPixel);
            const double distance=std::hypot(cursor.x()-x,cursor.y()-y);
            if (distance<bestDistance) {
                result={&*candidate,axis,QPointF(x,y)};
                bestDistance=distance;
            }
        }
    }
    return result;
}
}

AccelPlot::AccelPlot(QQuickItem *parent):QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setAcceptHoverEvents(true);
    connect(this,&QQuickItem::visibleChanged,this,[this]{
        if (!isVisible()) {
            m_hoverPosition.reset();
        }
        if (isVisible() && (!m_controller || !m_controller->paused())) {
            capture();
        }
    });
}
void AccelPlot::hoverEnterEvent(QHoverEvent *event)
{
    hoverMoveEvent(event);
}

void AccelPlot::hoverMoveEvent(QHoverEvent *event)
{
    m_hoverPosition=event->position();
    update();
}

void AccelPlot::hoverLeaveEvent(QHoverEvent *)
{
    m_hoverPosition.reset();
    update();
}

QRectF AccelPlot::panelPlot(int panel, int panels) const
{
    const double panelHeight=height()/panels;
    return QRectF(86,panel*panelHeight+30,width()-104,panelHeight-58);
}

void AccelPlot::wheelEvent(QWheelEvent *event)
{
    const QPointF cursor=event->position();
    if (!m_controller || m_snapshot.empty() || !m_mask || width()<150 || height()<100) {
        event->ignore();
        return;
    }
    const int panels=m_stacked?std::popcount(unsigned(m_mask)):1;
    const int panel=std::clamp(int(cursor.y()*panels/height()),0,panels-1);
    const QRectF plot=panelPlot(panel,panels);
    const int angle=event->angleDelta().y();
    const double steps=angle?angle/120.0:event->pixelDelta().y()/40.0;
    if (!steps || plot.height()<20 || !plot.contains(cursor)) {
        event->ignore();
        return;
    }
    event->accept();
    const double zoomed=std::clamp(m_window*std::pow(zoomFactorPerStep,steps),
                                  minimumZoomWindowSeconds,double(AccelController::binaryHistorySeconds));
    if (zoomed==m_window) {
        return;
    }

    // 暂停会捕获完整缓存。先记录当前视图下的时间，避免新样本改变缩放锚点。
    const double fraction=(cursor.x()-plot.left())/plot.width();
    const double anchor=windowStart()+fraction*m_window;
    if (!m_controller->paused()) {
        m_controller->setPaused(true);
    }
    m_window=zoomed;
    const double earliest=earliestWindowStart();
    const double latest=latestWindowStart();
    const double target=std::clamp(anchor-fraction*m_window,earliest,latest);
    m_historyPosition=latest>earliest?(target-earliest)/(latest-earliest):1.0;
    m_hoverPosition=cursor;
    update();
    emit appearanceChanged();
    emit viewChanged();
}

void AccelPlot::capture()
{
    const bool paused=m_controller && m_controller->paused();
    if (!isVisible() && !paused) return;
    if (m_controller) {
        const auto &samples=m_controller->samples();
        if (samples.empty()) m_snapshot.clear();
        else {
            // 运行时只复制当前窗口；暂停时冻结整个缓存，拖动时不再复制。
            const double begin=paused?0.0:std::max(0.0,samples.back().seconds-m_window);
            auto first=std::lower_bound(samples.cbegin(),samples.cend(),begin,
                [](const AccelSample &sample,double time) { return sample.seconds<time; });
            m_snapshot.assign(first,samples.cend());
        }
    } else m_snapshot.clear();
    m_historyPosition=1.0;
    update();
    emit viewChanged();
}
void AccelPlot::setController(AccelController *value)
{
    if (m_controller==value) return;
    if (m_controller) disconnect(m_controller,nullptr,this,nullptr);
    m_controller=value;
    if (value) {
        connect(value,&AccelController::changed,this,[this]{ if (!m_controller->paused() || m_controller->pointCount()==0) capture(); });
        connect(value,&AccelController::pausedChanged,this,[this]{
            const bool restore=!m_controller->paused() && m_window!=m_selectedWindow;
            if (restore) {
                m_window=m_selectedWindow;
            }
            capture();
            if (restore) {
                emit appearanceChanged();
            }
        });
        connect(value,&QObject::destroyed,this,[this]{
            m_snapshot.clear();
            m_historyPosition=1.0;
            update();
            emit viewChanged();
        });
    }
    capture(); emit controllerChanged();
}
void AccelPlot::setTimeWindow(double v) {
    if (!std::isfinite(v)) return;
    v=std::clamp(v,1.0,double(AccelController::binaryHistorySeconds));
    m_selectedWindow=v;
    if (m_window==v) return;
    m_window=v;
    if (!m_controller || !m_controller->paused()) {
        capture();
    } else {
        update();
        emit viewChanged();
    }
    emit appearanceChanged();
}

double AccelPlot::latestWindowStart() const
{
    return m_snapshot.empty()?0.0:std::max(0.0,m_snapshot.back().seconds-m_window);
}

double AccelPlot::earliestWindowStart() const
{
    return m_snapshot.empty()?0.0:std::min(m_snapshot.front().seconds,latestWindowStart());
}

bool AccelPlot::canPan() const
{
    return m_controller && m_controller->paused() && !m_snapshot.empty() &&
           m_snapshot.front().seconds<latestWindowStart();
}

double AccelPlot::windowStart() const
{
    return std::lerp(earliestWindowStart(),latestWindowStart(),m_historyPosition);
}

void AccelPlot::setHistoryPosition(double position)
{
    if (!canPan() || !std::isfinite(position)) {
        return;
    }
    position=std::clamp(position,0.0,1.0);
    if (m_historyPosition==position) {
        return;
    }
    m_historyPosition=position;
    update();
    emit viewChanged();
}
void AccelPlot::setStacked(bool v) { m_stacked=v; update(); emit appearanceChanged(); }
void AccelPlot::setRawValues(bool v) { m_raw=v; update(); emit appearanceChanged(); }
void AccelPlot::setChannel(int v) { if (m_channel != v) { m_channel=v; update(); emit appearanceChanged(); } }
void AccelPlot::setAxisMask(int v) { m_mask=v&7; update(); emit appearanceChanged(); }
void AccelPlot::setTextColor(QColor v) { m_text=v; update(); emit appearanceChanged(); }
void AccelPlot::setGridColor(QColor v) { m_grid=v; update(); emit appearanceChanged(); }
void AccelPlot::paint(QPainter *p)
{
    p->setRenderHint(QPainter::Antialiasing); p->setPen(m_text);
    QFont font=p->font(); font.setPixelSize(12); p->setFont(font);
    if (width()<150 || height()<100) return;
    if (m_snapshot.empty() || !m_mask) {
        p->drawText(boundingRect().adjusted(12,12,-12,-12),Qt::AlignCenter,
            !m_mask ? QStringLiteral("请至少勾选一个轴")
                    : m_channel ? QStringLiteral("等待三轴数据\n打开 RS485 串口，读取配置后开始采集")
                                : QStringLiteral("等待三轴数据\n打开连接 USART2 / RS485 的串口，或导入已有日志"));
        return;
    }
    const std::array<QColor,3> colors={QColor("#4285EF"),QColor("#16A085"),QColor("#E78A28")};
    const std::array<QString,3> labels={QStringLiteral("X"),QStringLiteral("Y"),QStringLiteral("Z")};
    const QString unit=m_channel==1 ? QStringLiteral("°") : (m_raw?QStringLiteral("LSB"):QStringLiteral("mg"));
    QList<int> axes; for (int a=0;a<3;++a) if (m_mask&(1<<a)) axes<<a;
    const int panels=m_stacked?int(axes.size()):1;
    const double begin=windowStart();
    const auto firstVisible=std::lower_bound(m_snapshot.cbegin(),m_snapshot.cend(),begin,
        [](const AccelSample &sample,double time) { return sample.seconds<time; });
    const auto endVisible=m_historyPosition==1.0 ? m_snapshot.cend() :
        std::upper_bound(firstVisible,m_snapshot.cend(),begin+m_window,
            [](double time,const AccelSample &sample) { return time<sample.seconds; });
    const auto visibleCount=std::distance(firstVisible,endVisible);
    if (!visibleCount) {
        p->drawText(boundingRect(),Qt::AlignCenter,QStringLiteral("这个时间段没有采样数据"));
        return;
    }
    const auto &lastVisible=*std::prev(endVisible);
    const int timeDecimals=m_window<0.5?3:m_window<5.0?2:1;
    for (int panel=0;panel<panels;++panel) {
        const auto panelAxes=m_stacked?QList<int>{axes[panel]}:axes;
        const QRectF plot=panelPlot(panel,panels);
        if (plot.height()<20) continue;
        double low=std::numeric_limits<double>::infinity(),high=-low;
        for (auto it=firstVisible;it!=endVisible;++it) {
            for (int a:panelAxes) {
                const double v=it->plotValue(a,m_raw,m_channel);
                low=std::min(low,v);
                high=std::max(high,v);
            }
        }
        if (!std::isfinite(low)) continue;
        const double span=std::max(high-low,m_raw?10.0:1.0),mid=(low+high)/2;
        low=mid-span*0.6; high=mid+span*0.6;
        p->setPen(m_grid);
        for (int i=0;i<=4;++i) {
            const double y=plot.top()+plot.height()*i/4;
            p->drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));
            p->setPen(m_text);
            p->drawText(QRectF(0,y-9,77,18),Qt::AlignRight|Qt::AlignVCenter,QString::number(high-(high-low)*i/4,'f',m_raw?0:2));
            p->setPen(m_grid);
        }
        for (int i=0;i<=5;++i) {
            const double x=plot.left()+plot.width()*i/5;
            p->drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
            p->setPen(m_text);
            p->drawText(QRectF(x-30,plot.bottom()+5,60,18),Qt::AlignCenter,
                        QString::number(begin+m_window*i/5,'f',timeDecimals));
            p->setPen(m_grid);
        }
        int legend=0;
        for (int a:panelAxes) {
            p->setPen(colors[a]);
            const double last=lastVisible.plotValue(a,m_raw,m_channel);
            p->drawText(QRectF(plot.left()+legend*220,plot.top()-27,215,20),Qt::AlignLeft|Qt::AlignVCenter,
                        labels[a]+QStringLiteral("  %1 %2").arg(last,0,'f',m_raw?0:3).arg(unit));
            ++legend;
            std::vector<QLineF> lines;
            lines.reserve(2 * (size_t(plot.width()) + 1));
            PixelColumn column;
            QPointF previous;
            bool startsSegment=true;
            const double xScale=plot.width()/m_window;
            const double yScale=plot.height()/(high-low);
            for (auto it=firstVisible;it!=endVisible;++it) {
                const auto &s=*it;
                const double v=s.plotValue(a,m_raw,m_channel);
                const double dx=(s.seconds-begin)*xScale;
                const int index=int(dx);
                if (column.index>=0 && (column.index!=index || s.gap)) {
                    column.appendLines(lines,previous,startsSegment);
                    previous=column.last;
                    column.index=-1;
                    startsSegment=s.gap;
                }
                column.add(index,QPointF(plot.left()+index,plot.bottom()-(v-low)*yScale));
            }
            if (column.index>=0) {
                column.appendLines(lines,previous,startsSegment);
            }
            p->save();
            p->setClipRect(plot);
            // 独立的细线段避免高密度峰谷交叉时生成复杂描边路径。
            p->setRenderHint(QPainter::Antialiasing,false);
            p->setPen(QPen(colors[a],1));
            p->drawLines(lines.data(),int(lines.size()));
            if (visibleCount==1) { p->setBrush(colors[a]); p->drawEllipse(column.last,3,3); }
            p->restore();
        }
        p->setPen(m_text);
        p->drawText(QRectF(plot.right()+2,plot.bottom()+5,14,18),Qt::AlignRight,QStringLiteral("s"));
        if (!m_hoverPosition || !plot.contains(*m_hoverPosition)) {
            continue;
        }
        const auto hovered=findHoverSample(firstVisible,endVisible,panelAxes,plot,*m_hoverPosition,
                                           begin,m_window,low,high,m_raw,m_channel);
        if (!hovered.sample) {
            continue;
        }
        p->save();
        p->setPen(QPen(colors[hovered.axis],1,Qt::DashLine));
        p->drawLine(QPointF(hovered.marker.x(),plot.top()),QPointF(hovered.marker.x(),plot.bottom()));
        p->setPen(Qt::NoPen);
        p->setBrush(colors[hovered.axis]);
        p->drawEllipse(hovered.marker,4,4);

        const double value=hovered.sample->plotValue(hovered.axis,m_raw,m_channel);
        const QString label=QStringLiteral("%1  %2 %3   ·   %4 s")
            .arg(labels[hovered.axis]).arg(value,0,'f',m_raw?0:3).arg(unit)
            .arg(hovered.sample->seconds,0,'f',hovered.sample->binary?6:3);
        const QFontMetricsF metrics(p->font());
        const QSizeF size(metrics.horizontalAdvance(label)+16,metrics.height()+10);
        const double x=std::clamp(m_hoverPosition->x()+12,4.0,std::max(4.0,width()-size.width()-4));
        const double y=std::clamp(m_hoverPosition->y()-size.height()-8,4.0,height()-size.height()-4);
        const QRectF tooltip(QPointF(x,y),size);
        p->setBrush(m_text);
        p->drawRoundedRect(tooltip,5,5);
        p->setPen(m_text.lightness()>127?Qt::black:Qt::white);
        p->drawText(tooltip,Qt::AlignCenter,label);
        p->restore();
    }
}
