#include "PresetPanel.h"

#include "Theme.h"

#include <XvMedia/XvCatalog.h>

#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

PresetPanel::PresetPanel(QWidget *parent) : QWidget(parent), m_search(new QLineEdit), m_tree(new QTreeWidget), m_description(new QLabel)
{
    m_search->setPlaceholderText(tr("Search: mp4, dvd, prores, mp3, …"));
    m_search->setClearButtonEnabled(true);
    m_tree->setHeaderHidden(true);
    m_tree->setIndentation(14);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_description->setObjectName(QStringLiteral("hint"));
    m_description->setWordWrap(true);
    m_description->setMinimumHeight(m_description->fontMetrics().height() * 2 + 4);
    m_description->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    auto *save = new QPushButton(tr("Save these settings as a preset…"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    layout->addWidget(m_search);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_description);
    layout->addWidget(save);

    connect(m_search, &QLineEdit::textChanged, this, &PresetPanel::filter);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        const QList<QTreeWidgetItem *> items = m_tree->selectedItems();
        const QString id = items.isEmpty() ? QString() : items.first()->data(0, Qt::UserRole).toString();
        if (!id.isEmpty() && id != m_current)
            choose(id);
    });
    // Clicking a preset again takes back the changes
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *i) {
        const QString id = i->data(0, Qt::UserRole).toString();
        if (const XvPreset *p = find(id); p && !(p->settings == m_settings))
            choose(id);
    });
    connect(save, &QPushButton::clicked, this, &PresetPanel::savePreset);
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](QPoint where) {
        const QTreeWidgetItem *i = m_tree->itemAt(where);
        const QString id = i ? i->data(0, Qt::UserRole).toString() : QString();
        if (!id.startsWith(QStringLiteral("user:")))
            return;
        QMenu menu;
        if (menu.addAction(tr("Delete this preset")) == menu.exec(m_tree->viewport()->mapToGlobal(where))) {
            m_store.remove(id);
            if (m_current == id)
                m_current.clear();
            fill();
        }
    });
    fill();
}

void PresetPanel::fill()
{
    const QSignalBlocker blocker(m_tree);
    m_tree->clear();
    QTreeWidgetItem *group = nullptr;
    const auto add = [&](const XvPreset &p, const QString &groupName) {
        if (!group || group->text(0) != groupName) {
            group = new QTreeWidgetItem(m_tree, {groupName});
            group->setFlags(Qt::ItemIsEnabled);
            group->setForeground(0, Theme::dim);
            group->setExpanded(true);
        }
        auto *i = new QTreeWidgetItem(group, {QString::fromStdString(p.name)});
        i->setData(0, Qt::UserRole, QString::fromStdString(p.id));
        i->setToolTip(0, QString::fromStdString(p.description));
    };
    for (const XvPreset &p : m_store.presets())
        add(p, tr("My presets"));
    for (const XvPreset &p : XvCatalog::presets())
        add(p, QString::fromStdString(p.group));
    if (QTreeWidgetItem *i = itemOf(m_current))
        i->setSelected(true);
    filter(m_search->text());
}

const XvPreset *PresetPanel::find(const QString &id) const
{
    for (const XvPreset &p : m_store.presets())
        if (p.id == id.toStdString())
            return &p;
    return XvCatalog::preset(id.toStdString());
}

QTreeWidgetItem *PresetPanel::itemOf(const QString &id) const
{
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g)
        for (int i = 0; i < m_tree->topLevelItem(g)->childCount(); ++i)
            if (m_tree->topLevelItem(g)->child(i)->data(0, Qt::UserRole).toString() == id)
                return m_tree->topLevelItem(g)->child(i);
    return nullptr;
}

void PresetPanel::filter(const QString &text)
{
    const QStringList words = text.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        bool any = false;
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem *item = group->child(i);
            const XvPreset *p = find(item->data(0, Qt::UserRole).toString());
            const QString all = (group->text(0) + QLatin1Char(' ') + item->text(0) + QLatin1Char(' ') + item->toolTip(0) + QLatin1Char(' ')
                                 + (p ? QString::fromStdString(p->settings.container) : QString())).toLower();
            const bool fits = std::all_of(words.begin(), words.end(), [&](const QString &w) { return all.contains(w); });
            item->setHidden(!fits);
            any = any || fits;
        }
        group->setHidden(!any);
        group->setExpanded(true);
    }
}

void PresetPanel::choose(const QString &id)
{
    const XvPreset *p = find(id);
    if (!p)
        return;
    m_current = id;
    m_settings = p->settings;
    if (QTreeWidgetItem *i = itemOf(id)) {
        const QSignalBlocker blocker(m_tree);
        m_tree->clearSelection();
        i->setSelected(true);
        m_tree->scrollToItem(i);
    }
    describeCurrent();
    emit chosen(m_settings);
}

void PresetPanel::setSettings(const XvOutputSettings &settings)
{
    m_settings = settings;
    describeCurrent();
}

QString PresetPanel::currentName() const
{
    const XvPreset *p = find(m_current);
    if (!p)
        return tr("Own settings");
    const QString name = QString::fromStdString(p->name);
    return p->settings == m_settings ? name : tr("%1 (changed)").arg(name);
}

void PresetPanel::describeCurrent()
{
    const XvPreset *p = find(m_current);
    if (p && !(p->settings == m_settings))
        m_description->setText(tr("%1. Click it again to take the changes back.").arg(currentName()));
    else
        m_description->setText(p ? QString::fromStdString(p->description) : QString());
}

void PresetPanel::savePreset()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save preset"), tr("Name:"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!m_store.save(name, m_settings)) {
        QMessageBox::warning(this, tr("Save preset"), tr("The preset could not be written."));
        return;
    }
    m_current = QStringLiteral("user:") + name;
    fill();
    describeCurrent();
}
