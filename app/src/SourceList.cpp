#include "SourceList.h"

#include "Icons.h"
#include "Theme.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QUrl>

#include <algorithm>

static const QString rowFormat = QStringLiteral("application/x-xvmediaeditor-row");

QString describe(const XvMediaInfo &info)
{
    QStringList parts;
    if (const XvTrack *v = info.best(XvTrackType::Video)) {
        parts << QStringLiteral("%1 × %2").arg(v->width).arg(v->height);
        if (v->frameRate > 0)
            parts << QObject::tr("%1 fps").arg(QLocale().toString(v->frameRate, 'g', 5));
        if (!info.live)
            parts << QString::fromStdString(v->codec);
    }
    if (const XvTrack *a = info.best(XvTrackType::Audio); a && info.live)
        parts << QObject::tr("%1 kHz").arg(QLocale().toString(a->sampleRate / 1000.0, 'g', 4));
    else if (a)
        parts << QString::fromStdString(a->codec);
    return parts.join(QStringLiteral(", "));
}

QStringList droppedUrls(const QMimeData *data)
{
    QStringList out;
    for (const QUrl &url : data->urls())
        out << (url.isLocalFile() ? url.toLocalFile() : url.toString());
    return out;
}

// ---- Model -------------------------------------------------------------------------

QVariant SourceModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_sources.size())
        return {};
    const Source &s = m_sources[index.row()];
    if (role == Qt::DisplayRole)
        return s.title;
    if (role == Qt::ToolTipRole)
        return s.message.isEmpty() ? s.url : s.url + QStringLiteral("\n") + s.message;
    if (role == Qt::UserRole)
        return s.id;
    return {};
}

Qt::ItemFlags SourceModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled : Qt::ItemIsDropEnabled;
}

QStringList SourceModel::mimeTypes() const
{
    return {rowFormat};
}

QMimeData *SourceModel::mimeData(const QModelIndexList &indexes) const
{
    auto *data = new QMimeData;
    if (!indexes.isEmpty())
        data->setData(rowFormat, QByteArray::number(indexes.first().row()));
    return data;
}

bool SourceModel::dropMimeData(const QMimeData *data, Qt::DropAction, int row, int, const QModelIndex &)
{
    if (!data->hasFormat(rowFormat))
        return false;
    const int from = data->data(rowFormat).toInt();
    const int to = row < 0 ? int(m_sources.size()) : row;
    move(from, to > from ? to - 1 : to);
    return false; // otherwise the view removes the row
}

int SourceModel::add(const QString &url, const QString &title, int row)
{
    row = row < 0 ? int(m_sources.size()) : row;
    beginInsertRows({}, row, row);
    Source s;
    s.id = m_nextId++;
    s.url = url;
    s.title = title;
    m_sources.insert(row, s);
    endInsertRows();
    return s.id;
}

void SourceModel::remove(const QList<int> &rows)
{
    QList<int> descending = rows;
    std::sort(descending.begin(), descending.end(), std::greater<>());
    for (const int row : descending) {
        beginRemoveRows({}, row, row);
        m_sources.removeAt(row);
        endRemoveRows();
    }
}

void SourceModel::move(int from, int to)
{
    if (from == to || from < 0 || to < 0 || from >= m_sources.size() || to >= m_sources.size())
        return;
    beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
    m_sources.move(from, to);
    endMoveRows();
}

int SourceModel::rowOf(int id) const
{
    for (int i = 0; i < m_sources.size(); ++i)
        if (m_sources[i].id == id)
            return i;
    return -1;
}

const Source *SourceModel::find(int id) const
{
    const int row = rowOf(id);
    return row < 0 ? nullptr : &m_sources[row];
}

// ---- View --------------------------------------------------------------------------

namespace {

class Delegate : public QStyledItemDelegate {
public:
    Delegate(SourceModel *model, QObject *parent) : QStyledItemDelegate(parent), m_model(model) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {200, 66}; }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const Source &s = m_model->sources()[index.row()];
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        const bool selected = option.state & QStyle::State_Selected;
        const QRect r = option.rect;
        if (selected)
            p->fillRect(r, QColor(0x3a, 0x33, 0x23));
        else if (option.state & QStyle::State_MouseOver)
            p->fillRect(r, QColor(0x22, 0x25, 0x2a));

        const QRect picture(r.left() + 8, r.top() + 8, 88, 50);
        p->fillRect(picture, Theme::frame);
        if (!s.thumbnail.isNull()) {
            const QSize size = s.thumbnail.size().scaled(picture.size(), Qt::KeepAspectRatio);
            QRect target({}, size);
            target.moveCenter(picture.center());
            p->drawImage(target, s.thumbnail);
        } else {
            QRectF symbol(0, 0, 24, 24);
            symbol.moveCenter(QRectF(picture).center());
            drawIcon(*p, s.isReadable() && !s.video() ? Icon::Note : Icon::Film, symbol, QColor(0x5a, 0x5f, 0x68));
        }
        if (s.info.duration > 0) {
            QFont small = option.font;
            small.setPointSizeF(small.pointSizeF() * 0.8);
            p->setFont(small);
            const QString time = formatTime(s.info.duration);
            const QRect box = QFontMetrics(small).boundingRect(time).adjusted(-3, -1, 3, 1);
            QRect label({}, box.size());
            label.moveBottomRight(picture.bottomRight() - QPoint(2, 2));
            p->fillRect(label, QColor(0, 0, 0, 170));
            p->setPen(Qt::white);
            p->drawText(label, Qt::AlignCenter, time);
        }

        const QRect text(picture.right() + 10, r.top() + 8, r.right() - picture.right() - 18, 50);
        p->setFont(option.font);
        const QFontMetrics metrics(option.font);
        p->setPen(selected ? QColor(0xff, 0xd8, 0x82) : Theme::text);
        p->drawText(text.adjusted(0, 0, 0, -30), Qt::AlignLeft | Qt::AlignTop, metrics.elidedText(s.title, Qt::ElideMiddle, text.width()));

        QString second = describe(s.info), third;
        QColor colour = Theme::dim;
        switch (s.state) {
        case Source::State::Reading: second = SourceModel::tr("Reading…"); break;
        case Source::State::Unreadable:
            second = SourceModel::tr("Cannot be opened");
            third = s.message;
            colour = Theme::danger;
            break;
        case Source::State::Ready: third = edits(s); break;
        case Source::State::Waiting: third = SourceModel::tr("Waiting"); break;
        case Source::State::Running: break;
        case Source::State::Done:
            third = SourceModel::tr("Done") + (s.message.isEmpty() ? QString() : QStringLiteral(" · ") + s.message);
            colour = Theme::good;
            break;
        case Source::State::Failed:
            third = s.message;
            colour = Theme::danger;
            break;
        case Source::State::Cancelled: third = SourceModel::tr("Cancelled"); break;
        }
        QFont small = option.font;
        small.setPointSizeF(small.pointSizeF() * 0.9);
        p->setFont(small);
        const QFontMetrics smallMetrics(small);
        p->setPen(s.state == Source::State::Unreadable ? Theme::danger : Theme::dim);
        p->drawText(text.adjusted(0, 18, 0, 0), Qt::AlignLeft | Qt::AlignTop, smallMetrics.elidedText(second, Qt::ElideRight, text.width()));
        if (s.state == Source::State::Running) {
            const QRectF bar(text.left(), text.bottom() - 7, text.width(), 5);
            p->setPen(Qt::NoPen);
            p->setBrush(Theme::frame);
            p->drawRoundedRect(bar, 2.5, 2.5);
            p->setBrush(Theme::accent);
            p->drawRoundedRect(QRectF(bar.topLeft(), QSizeF(std::max(5.0, bar.width() * std::clamp(s.progress, 0.0, 1.0)), bar.height())), 2.5, 2.5);
        } else {
            p->setPen(colour);
            p->drawText(text.adjusted(0, 34, 0, 4), Qt::AlignLeft | Qt::AlignTop, smallMetrics.elidedText(third, Qt::ElideRight, text.width()));
        }
        p->restore();
    }

private:
    static QString edits(const Source &s)
    {
        QStringList parts;
        if (s.edit.crop.isSet())
            parts << SourceModel::tr("cropped");
        if (s.edit.size.isSet())
            parts << SourceModel::tr("resized");
        if (s.edit.logo.isSet())
            parts << SourceModel::tr("logo");
        if (!s.tracks.empty())
            parts << SourceModel::tr("chosen tracks");
        return parts.join(QStringLiteral(", "));
    }
    SourceModel *m_model;
};

} // namespace

SourceView::SourceView(SourceModel *model, QWidget *parent) : QListView(parent), m_model(model)
{
    setModel(model);
    setItemDelegate(new Delegate(model, this));
    setSelectionMode(ExtendedSelection);
    setMouseTracking(true);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(true);
    setDragDropMode(DragDrop);
    setDefaultDropAction(Qt::MoveAction);
    setVerticalScrollMode(ScrollPerPixel);
    setUniformItemSizes(true);
    setMinimumWidth(240);
    connect(selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { emit currentSourceChanged(currentId()); });
    connect(model, &QAbstractItemModel::rowsRemoved, this, [this] { emit currentSourceChanged(currentId()); });
    connect(this, &QListView::doubleClicked, this, [this](const QModelIndex &i) { emit openRequested(i.data(Qt::UserRole).toInt()); });
}

QList<int> SourceView::selectedRows() const
{
    QList<int> rows;
    for (const QModelIndex &i : selectionModel()->selectedIndexes())
        rows << i.row();
    std::sort(rows.begin(), rows.end());
    return rows;
}

int SourceView::currentId() const
{
    return currentIndex().isValid() ? currentIndex().data(Qt::UserRole).toInt() : 0;
}

void SourceView::paintEvent(QPaintEvent *event)
{
    QListView::paintEvent(event);
    if (model()->rowCount() > 0)
        return;
    QPainter p(viewport());
    p.setPen(Theme::dim);
    QRectF symbol(0, 0, 40, 40);
    symbol.moveCenter(viewport()->rect().center() - QPointF(0, 42));
    drawIcon(p, Icon::Film, symbol, QColor(0x5a, 0x5f, 0x68));
    p.drawText(viewport()->rect().adjusted(16, 30, -16, 0), Qt::AlignCenter | Qt::TextWordWrap, tr("Drop video and audio files here\nor click “Add files”"));
}

void SourceView::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Delete))
        emit removeRequested();
    else
        QListView::keyPressEvent(event);
}

void SourceView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
    else
        QListView::dragEnterEvent(event);
}

void SourceView::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
    else
        QListView::dragMoveEvent(event);
}

void SourceView::dropEvent(QDropEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        emit m_model->filesDropped(droppedUrls(event->mimeData()));
        return;
    }
    // The view would only accept a drop between two rows
    const QModelIndex target = indexAt(event->position().toPoint());
    int row = target.isValid() ? target.row() : m_model->rowCount();
    if (target.isValid() && event->position().y() > visualRect(target).center().y())
        ++row;
    m_model->dropMimeData(event->mimeData(), Qt::MoveAction, row, 0, {});
    event->setDropAction(Qt::IgnoreAction); // the row has been moved already
    event->accept();
    stopAutoScroll();
    setState(NoState);
    viewport()->update();
}
