#include "dialogs/GitConfigDialog.h"

#include "git/GitRunner.h"
#include "ui/Widgets.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

const QString kName = QStringLiteral("user.name");
const QString kEmail = QStringLiteral("user.email");
const QString kDefaultBranch = QStringLiteral("init.defaultbranch");

struct ConfigEntry
{
    QString prefix; // origin ("file:...") or scope ("global", ...)
    QString key;
    QString value;  // null when the key has no value ("[core] bare")
};

// Parses `git config --null --list --show-origin|--show-scope`: prefix\0key\nvalue\0 ...
QList<ConfigEntry> parseList(const QByteArray &out)
{
    QList<ConfigEntry> result;
    const QList<QByteArray> fields = out.split('\0');
    for (qsizetype i = 0; i + 1 < fields.size(); i += 2) {
        const QString kv = QString::fromUtf8(fields[i + 1]);
        if (kv.isEmpty())
            continue;
        ConfigEntry e;
        e.prefix = QString::fromUtf8(fields[i]);
        const qsizetype nl = kv.indexOf(QLatin1Char('\n'));
        e.key = nl < 0 ? kv : kv.left(nl);
        e.value = nl < 0 ? QString() : kv.mid(nl + 1);
        result.append(e);
    }
    return result;
}

bool missingFile(const GitResult &r)
{
    return r.errorText().contains(QLatin1String("unable to read config file")) || r.errorText().trimmed().isEmpty();
}

// Git keys: section[.subsection].name; section and name are case-insensitive.
QString normalizeKey(const QString &key)
{
    const QString k = key.trimmed();
    const qsizetype first = k.indexOf(QLatin1Char('.')), last = k.lastIndexOf(QLatin1Char('.'));
    if (first <= 0 || last >= k.size() - 1)
        return QString();
    static const QRegularExpression part(QStringLiteral("^[A-Za-z0-9-]+$"));
    static const QRegularExpression name(QStringLiteral("^[A-Za-z][A-Za-z0-9-]*$"));
    const QString section = k.left(first), varName = k.mid(last + 1);
    if (!part.match(section).hasMatch() || !name.match(varName).hasMatch())
        return QString();
    return section.toLower() + k.mid(first, last - first + 1) + varName.toLower();
}

} // namespace

GitConfigDialog::GitConfigDialog(GitRunner *git, Scope scope, const QString &repo, QWidget *parent)
    : QDialog(parent)
    , m_git(git)
    , m_scope(scope)
    , m_workDir(scope == Scope::Local ? repo : QDir::homePath())
{
    setWindowTitle(scope == Scope::Global ? tr("Git settings — this computer")
                                          : tr("Git settings — %1").arg(QFileInfo(repo).fileName()));
    resize(620, 640);

    auto *v = new QVBoxLayout(this);
    v->setSpacing(10);

    auto *intro = new QLabel(scope == Scope::Global
                                 ? tr("These settings apply to every repository on this computer, "
                                      "unless a repository overrides them.")
                                 : tr("These settings apply to this repository only and override the "
                                      "computer-wide settings. Leave a field empty to use the computer-wide value."));
    intro->setWordWrap(true);
    v->addWidget(intro);
    m_fileLabel = new QLabel;
    m_fileLabel->setObjectName(QStringLiteral("sectionLabel"));
    m_fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_fileLabel->setWordWrap(true);
    v->addWidget(m_fileLabel);

    auto *identity = new QGroupBox(tr("Identity used for commits"));
    auto *idForm = new QFormLayout(identity);
    m_name = new QLineEdit;
    m_email = new QLineEdit;
    idForm->addRow(tr("Name"), m_name);
    idForm->addRow(tr("Email"), m_email);
    v->addWidget(identity);

    auto *common = new QGroupBox(tr("Common settings"));
    auto *form = new QFormLayout(common);
    if (scope == Scope::Global) {
        m_defaultBranch = new QLineEdit;
        m_defaultBranch->setPlaceholderText(QStringLiteral("master"));
        form->addRow(tr("Default branch for new repositories"), m_defaultBranch);
    }
    form->addRow(tr("Line endings (core.autocrlf)"),
                 makeChoice(QStringLiteral("core.autocrlf"), {QStringLiteral("true"), QStringLiteral("input"), QStringLiteral("false")}));
    form->addRow(tr("Pull strategy (pull.rebase)"),
                 makeChoice(QStringLiteral("pull.rebase"), {QStringLiteral("false"), QStringLiteral("true")}));
    form->addRow(tr("Set upstream on first push"),
                 makeChoice(QStringLiteral("push.autosetupremote"), {QStringLiteral("true"), QStringLiteral("false")}));
    form->addRow(tr("Prune deleted remote branches on fetch"),
                 makeChoice(QStringLiteral("fetch.prune"), {QStringLiteral("true"), QStringLiteral("false")}));
    v->addWidget(common);

    auto *advanced = new QGroupBox(tr("All other entries"));
    auto *av = new QVBoxLayout(advanced);
    m_table = new QTableWidget(0, 2);
    m_table->setHorizontalHeaderLabels({tr("Key"), tr("Value")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(0, 230);
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    av->addWidget(m_table, 1);
    auto *tableButtons = new QHBoxLayout;
    m_addBtn = new QPushButton(tr("Add entry"));
    m_removeBtn = new QPushButton(tr("Remove entry"));
    tableButtons->addWidget(m_addBtn);
    tableButtons->addWidget(m_removeBtn);
    tableButtons->addStretch(1);
    av->addLayout(tableButtons);
    v->addWidget(advanced, 1);

    auto *bottom = new QHBoxLayout;
    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("sectionLabel"));
    bottom->addWidget(m_status, 1);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    m_buttons->button(QDialogButtonBox::Save)->setObjectName(QStringLiteral("primary"));
    bottom->addWidget(m_buttons);
    v->addLayout(bottom);

    connect(m_buttons, &QDialogButtonBox::accepted, this, &GitConfigDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_addBtn, &QPushButton::clicked, this, [this] {
        addRow(QString(), QString(), true);
        const int row = m_table->rowCount() - 1;
        m_table->setCurrentCell(row, 0);
        m_table->editItem(m_table->item(row, 0));
    });
    connect(m_removeBtn, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row >= 0 && (m_table->item(row, 0)->flags() & Qt::ItemIsEditable))
            m_table->removeRow(row);
    });
    connect(m_table, &QTableWidget::currentCellChanged, this, [this](int row) {
        m_removeBtn->setEnabled(row >= 0 && (m_table->item(row, 0)->flags() & Qt::ItemIsEditable));
    });

    load();
}

QString GitConfigDialog::scopeFlag() const
{
    return m_scope == Scope::Global ? QStringLiteral("--global") : QStringLiteral("--local");
}

QComboBox *GitConfigDialog::makeChoice(const QString &key, const QStringList &values)
{
    auto *combo = new QComboBox;
    combo->addItem(tr("Not set"), QString());
    for (const QString &val : values)
        combo->addItem(val, val);
    m_choices.append({key, combo});
    return combo;
}

void GitConfigDialog::setBusy(bool busy, const QString &text)
{
    m_status->setText(text);
    m_buttons->button(QDialogButtonBox::Save)->setEnabled(!busy);
    for (QWidget *w : {static_cast<QWidget *>(m_table), static_cast<QWidget *>(m_addBtn)})
        w->setEnabled(!busy);
}

void GitConfigDialog::load()
{
    setBusy(true, tr("Loading…"));
    m_orig.clear();
    m_readOnly.clear();
    m_inherited.clear();
    m_origin.clear();
    m_loads = 2;
    const QPointer<GitConfigDialog> guard(this); // git outlives the dialog when it is closed early

    auto done = [this] {
        if (--m_loads == 0) {
            populate();
            setBusy(false);
        }
    };

    m_git->run(m_workDir, {QStringLiteral("config"), scopeFlag(), QStringLiteral("--null"), QStringLiteral("--list"),
                           QStringLiteral("--show-origin")},
               [this, guard, done](const GitResult &r) {
                   if (!guard)
                       return;
                   if (!r.ok() && !missingFile(r)) {
                       QMessageBox box(QMessageBox::Warning, windowTitle(), QString(), QMessageBox::Ok, this);
                       setOutputText(box, r.errorText());
                       box.exec();
                   } else if (r.ok()) {
                       QMap<QString, int> counts;
                       for (const ConfigEntry &e : parseList(r.out)) {
                           if (m_origin.isEmpty())
                               m_origin = e.prefix;
                           if (++counts[e.key] > 1 || e.value.isNull())
                               m_readOnly.insert(e.key);
                           m_orig.insert(e.key, e.value);
                       }
                       for (const QString &k : std::as_const(m_readOnly))
                           m_orig.remove(k);
                   }
                   done();
               });

    // Values from the wider scopes, shown as hints of what applies when a field is left empty.
    m_git->run(m_workDir, {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--list"), QStringLiteral("--show-scope")},
               [this, guard, done](const GitResult &r) {
                   if (!guard)
                       return;
                   const QStringList wider = m_scope == Scope::Global ? QStringList{QStringLiteral("system")}
                                                                      : QStringList{QStringLiteral("system"), QStringLiteral("global")};
                   if (r.ok())
                       for (const ConfigEntry &e : parseList(r.out))
                           if (wider.contains(e.prefix))
                               m_inherited.insert(e.key, e.value); // later scopes win
                   done();
               });
}

QString GitConfigDialog::inheritedHint(const QString &key) const
{
    const auto it = m_inherited.constFind(key);
    if (it == m_inherited.constEnd())
        return QString();
    return m_scope == Scope::Global ? tr("system: %1").arg(*it) : tr("computer-wide: %1").arg(*it);
}

void GitConfigDialog::populate()
{
    QString file = m_origin;
    if (file.startsWith(QLatin1String("file:")))
        file = file.mid(5);
    if (file.isEmpty())
        file = m_scope == Scope::Global ? QDir::home().filePath(QStringLiteral(".gitconfig"))
                                        : QDir(m_workDir).filePath(QStringLiteral(".git/config"));
    else if (QFileInfo(file).isRelative())
        file = QDir(m_workDir).filePath(file);
    m_fileLabel->setText(tr("File: %1").arg(QDir::toNativeSeparators(QDir::cleanPath(file))));

    auto setupEdit = [this](QLineEdit *edit, const QString &key, const QString &fallbackPlaceholder) {
        if (!edit)
            return;
        edit->setText(m_orig.value(key));
        const QString hint = inheritedHint(key);
        edit->setPlaceholderText(!hint.isEmpty() ? hint : fallbackPlaceholder);
        if (m_readOnly.contains(key)) {
            edit->setEnabled(false);
            edit->setToolTip(tr("This key has several values; edit it with git config."));
        }
    };
    setupEdit(m_name, kName, tr("Your Name"));
    setupEdit(m_email, kEmail, tr("you@example.com"));
    setupEdit(m_defaultBranch, kDefaultBranch, QStringLiteral("master"));

    for (const Choice &c : std::as_const(m_choices)) {
        const QString hint = inheritedHint(c.key);
        c.combo->setItemText(0, hint.isEmpty() ? tr("Not set") : tr("Not set (%1)").arg(hint));
        const QString val = m_orig.value(c.key);
        int idx = c.combo->findData(val);
        if (idx < 0) { // a value this form does not list, e.g. pull.rebase=merges: keep it selectable
            c.combo->addItem(val, val);
            idx = c.combo->count() - 1;
        }
        c.combo->setCurrentIndex(idx);
        c.combo->setEnabled(!m_readOnly.contains(c.key));
    }

    QSet<QString> formKeys{kName, kEmail};
    if (m_defaultBranch)
        formKeys.insert(kDefaultBranch);
    for (const Choice &c : std::as_const(m_choices))
        formKeys.insert(c.key);

    m_table->setRowCount(0);
    for (auto it = m_orig.constBegin(); it != m_orig.constEnd(); ++it)
        if (!formKeys.contains(it.key()))
            addRow(it.key(), it.value(), true);
    QStringList ro = m_readOnly.values();
    ro.sort();
    for (const QString &k : std::as_const(ro))
        if (!formKeys.contains(k))
            addRow(k, tr("(several values — edit with git config)"), false);
    m_removeBtn->setEnabled(false);
}

void GitConfigDialog::addRow(const QString &key, const QString &value, bool editable)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *k = new QTableWidgetItem(key);
    auto *v = new QTableWidgetItem(value);
    if (!editable) {
        for (QTableWidgetItem *it : {k, v}) {
            it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            it->setForeground(palette().color(QPalette::PlaceholderText));
        }
    }
    m_table->setItem(row, 0, k);
    m_table->setItem(row, 1, v);
}

void GitConfigDialog::accept()
{
    // Desired state of every key this dialog manages.
    QMap<QString, QString> want;
    auto takeEdit = [&](QLineEdit *edit, const QString &key) {
        if (edit && edit->isEnabled() && !edit->text().trimmed().isEmpty())
            want.insert(key, edit->text().trimmed());
    };
    takeEdit(m_name, kName);
    takeEdit(m_email, kEmail);
    takeEdit(m_defaultBranch, kDefaultBranch);
    QSet<QString> managed{kName, kEmail};
    if (m_defaultBranch)
        managed.insert(kDefaultBranch);
    for (const Choice &c : std::as_const(m_choices)) {
        managed.insert(c.key);
        const QString val = c.combo->currentData().toString();
        if (c.combo->isEnabled() && !val.isEmpty())
            want.insert(c.key, val);
    }
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QTableWidgetItem *k = m_table->item(row, 0);
        if (!(k->flags() & Qt::ItemIsEditable) || k->text().trimmed().isEmpty())
            continue;
        const QString key = normalizeKey(k->text());
        if (key.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), tr("\"%1\" is not a valid key. Use the form section.name, "
                                                         "e.g. core.editor or remote.origin.url.").arg(k->text().trimmed()));
            m_table->setCurrentCell(row, 0);
            return;
        }
        if (managed.contains(key) || want.contains(key) || m_readOnly.contains(key)) {
            QMessageBox::warning(this, windowTitle(), tr("\"%1\" is listed more than once or has its own field above.").arg(key));
            m_table->setCurrentCell(row, 0);
            return;
        }
        managed.insert(key);
        want.insert(key, m_table->item(row, 1)->text());
    }

    m_pending.clear();
    for (auto it = m_orig.constBegin(); it != m_orig.constEnd(); ++it)
        if (!want.contains(it.key()) && (managed.contains(it.key()) || !m_readOnly.contains(it.key())))
            m_pending.append({QStringLiteral("config"), scopeFlag(), QStringLiteral("--unset"), QStringLiteral("--"), it.key()});
    for (auto it = want.constBegin(); it != want.constEnd(); ++it)
        if (!m_orig.contains(it.key()) || m_orig.value(it.key()) != it.value())
            m_pending.append({QStringLiteral("config"), scopeFlag(), QStringLiteral("--"), it.key(), it.value()});

    if (m_pending.isEmpty()) {
        QDialog::accept();
        return;
    }
    setBusy(true, tr("Saving…"));
    runNext();
}

void GitConfigDialog::runNext()
{
    if (m_pending.isEmpty()) {
        QDialog::accept();
        return;
    }
    const QStringList args = m_pending.takeFirst();
    const QPointer<GitConfigDialog> guard(this);
    m_git->run(m_workDir, args, [this, guard, args](const GitResult &r) {
        if (!guard)
            return;
        if (!r.ok()) {
            m_pending.clear();
            const QString key = args.value(args.size() - (args.contains(QStringLiteral("--unset")) ? 1 : 2));
            QMessageBox box(QMessageBox::Warning, windowTitle(), QString(), QMessageBox::Ok, this);
            setOutputText(box, r.errorText(), tr("Could not save %1:\n\n").arg(key));
            box.exec();
            load(); // show what is actually stored now
            return;
        }
        runNext();
    });
}
