// The History tab: which commits it lists, the filters, the graph and the selected commit.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "diff/ImageDiffView.h"
#include "git/CommitGraph.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/CommitHeader.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {

const QString kAllBranches = QStringLiteral("*");

QString shortRef(const QString &ref)
{
    QString r = ref;
    for (const char *prefix : {"refs/heads/", "refs/remotes/"})
        if (r.startsWith(QLatin1String(prefix)))
            return r.mid(int(qstrlen(prefix)));
    return r;
}

} // namespace

bool MainWindow::plainLog() const
{
    return m_logScope.isEmpty() && !m_logFilter.active();
}

void MainWindow::setLogScope(const QString &scope)
{
    m_logScope = scope;
    reloadLog();
}

void MainWindow::setLogFilter(const LogFilter &filter)
{
    m_logFilter = filter;
    reloadLog();
}

void MainWindow::reloadLog()
{
    updateLogBar();
    m_historyKey.clear();
    loadHistory();
}

void MainWindow::updateLogBar()
{
    m_scopeButton->setText((m_logScope.isEmpty()           ? tr("Current branch")
                            : m_logScope == kAllBranches ? tr("All branches")
                                                         : shortRef(m_logScope))
                           + QStringLiteral("  ▾"));
    QStringList parts;
    if (!m_logFilter.author.isEmpty())
        parts << tr("by %1").arg(m_logFilter.author);
    if (m_logFilter.since.isValid())
        parts << tr("from %1").arg(m_logFilter.since.toString(Qt::ISODate));
    if (m_logFilter.until.isValid())
        parts << tr("to %1").arg(m_logFilter.until.toString(Qt::ISODate));
    if (!m_logFilter.code.isEmpty())
        parts << tr("changing \"%1\"").arg(m_logFilter.code);
    if (!m_logFilter.path.isEmpty())
        parts << tr("in %1").arg(m_logFilter.path);
    m_filterButton->setText(parts.isEmpty() ? tr("Filter…") : parts.join(QStringLiteral(", ")));
    m_filterButton->setToolTip(parts.isEmpty() ? tr("Show only commits by author, date, folder or changed code") : m_filterButton->text());
    m_filterClear->setVisible(!parts.isEmpty());
}

void MainWindow::showScopePopup()
{
    if (m_repo.isEmpty())
        return;
    QList<PopupList::Item> items{{tr("Current branch"), QString(), QString(), m_logScope.isEmpty()},
                                 {tr("All branches"), kAllBranches, QString(), m_logScope == kAllBranches}};
    auto group = [this, &items](const QString &title, const QString &prefix, Icons::Kind icon) {
        bool first = true;
        for (const QByteArray &line : m_refsKey.split('\n')) {
            const QString ref = QString::fromUtf8(line.left(line.indexOf(' ')));
            if (!ref.startsWith(prefix) || (icon == Icons::Remote && ref.endsWith(QLatin1String("/HEAD"))))
                continue;
            if (first) {
                PopupList::Item header;
                header.text = title;
                header.header = true;
                items.append(header);
            }
            first = false;
            items.append({shortRef(ref), ref, shortRef(ref), ref == m_logScope, QString(), icon});
        }
    };
    group(tr("Local branches"), QStringLiteral("refs/heads/"), Icons::Branch);
    group(tr("Remote branches"), QStringLiteral("refs/remotes/"), Icons::Remote);
    m_scopePopup->setItems(items);
    m_scopePopup->popup(m_scopeButton);
}

void MainWindow::editLogFilter()
{
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("logFilter"));
    dlg.setWindowTitle(tr("Filter commits"));
    dlg.setMinimumWidth(440);
    auto *v = new QVBoxLayout(&dlg);
    auto *grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
    auto *author = new QLineEdit(m_logFilter.author);
    author->setObjectName(QStringLiteral("filterAuthor"));
    author->setPlaceholderText(tr("Part of a name or email"));
    grid->addWidget(new QLabel(tr("Author")), 0, 0);
    grid->addWidget(author, 0, 1);
    auto dateRow = [&](int row, const QString &text, const QDate &value, const char *name) {
        auto *on = new QCheckBox(text);
        auto *date = new QDateEdit(value.isValid() ? value : QDate::currentDate());
        date->setObjectName(QLatin1String(name));
        date->setCalendarPopup(true);
        date->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
        on->setChecked(value.isValid());
        date->setEnabled(value.isValid());
        connect(on, &QCheckBox::toggled, date, &QWidget::setEnabled);
        grid->addWidget(on, row, 0);
        grid->addWidget(date, row, 1);
        return std::pair(on, date);
    };
    const auto [sinceOn, since] = dateRow(1, tr("From"), m_logFilter.since, "filterSince");
    const auto [untilOn, until] = dateRow(2, tr("To"), m_logFilter.until, "filterUntil");
    sinceOn->setObjectName(QStringLiteral("filterSinceOn"));
    untilOn->setObjectName(QStringLiteral("filterUntilOn"));
    auto *path = new QLineEdit(m_logFilter.path);
    path->setObjectName(QStringLiteral("filterPath"));
    path->setPlaceholderText(tr("Folder or file, e.g. src/ui"));
    grid->addWidget(new QLabel(tr("Path")), 3, 0);
    grid->addWidget(path, 3, 1);
    auto *code = new QLineEdit(m_logFilter.code);
    code->setObjectName(QStringLiteral("filterCode"));
    code->setPlaceholderText(tr("Text that the commit adds or removes"));
    code->setToolTip(tr("Finds the commits where this text appears or goes away, in upper or lower case.\n"
                        "This reads every change, so it can take a while in a large repository; a path or a date makes it faster."));
    grid->addWidget(new QLabel(tr("Code")), 4, 0);
    grid->addWidget(code, 4, 1);
    v->addLayout(grid);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    LogFilter f;
    f.author = author->text().trimmed();
    if (sinceOn->isChecked())
        f.since = since->date();
    if (untilOn->isChecked())
        f.until = until->date();
    f.path = QDir::fromNativeSeparators(path->text().trimmed());
    while (f.path.endsWith(QLatin1Char('/')))
        f.path.chop(1);
    if (!code->text().trimmed().isEmpty())
        f.code = code->text(); // spaces at the ends count
    setLogFilter(f);
}

QStringList MainWindow::logArgs() const
{
    QStringList args{QStringLiteral("--literal-pathspecs"), QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("500"),
                     QString::fromLatin1(GitParse::kLogFormat)};
    if (!m_logFilter.author.isEmpty() || !m_logFilter.code.isEmpty())
        args << QStringLiteral("-i"); // for both
    if (!m_logFilter.code.isEmpty())
        args << QStringLiteral("-S") + m_logFilter.code;
    if (!m_logFilter.author.isEmpty())
        args << QStringLiteral("--fixed-strings") << QStringLiteral("--author=") + m_logFilter.author;
    if (m_logFilter.since.isValid())
        args << QStringLiteral("--since=%1T00:00:00").arg(m_logFilter.since.toString(Qt::ISODate));
    if (m_logFilter.until.isValid())
        args << QStringLiteral("--until=%1T23:59:59").arg(m_logFilter.until.toString(Qt::ISODate));
    if (m_logScope == kAllBranches)
        args << QStringLiteral("HEAD") << QStringLiteral("--branches") << QStringLiteral("--remotes") << QStringLiteral("--tags");
    else
        args << (m_logScope.isEmpty() ? QStringLiteral("HEAD") : m_logScope);
    args << QStringLiteral("--");
    if (!m_logFilter.path.isEmpty())
        args << m_logFilter.path;
    return args;
}

void MainWindow::loadHistory()
{
    const QByteArray key = logKey();
    const QByteArray running = m_repo.toUtf8() + '\n' + key;
    // A search through the changes can take longer than the time to the next refresh: let it finish.
    if (m_hasHead && m_logProcess && m_logRunning == running)
        return;
    const quint64 token = ++m_historyToken; // the branch or filter may change while git is running
    GitRunner::cancel(m_logProcess); // its answer is no longer wanted
    if (!m_hasHead) {
        m_commits.clear();
        m_historyKey.clear();
        m_historyList->clear();
        m_commitFiles->clear();
        return;
    }
    const QString repo = m_repo;
    const QString searching = tr("Searching the changes of every commit…");
    if (!m_logFilter.code.isEmpty())
        m_statusLabel->setText(searching);
    else if (m_statusLabel->text() == searching)
        m_statusLabel->clear(); // of a search that has just been cancelled
    m_logRunning = running;
    m_logProcess = m_git->run(repo, logArgs(), [this, token, repo, key, searching](const GitResult &r) {
        if (token != m_historyToken)
            return;
        m_logRunning.clear();
        if (repo != m_repo)
            return;
        if (m_statusLabel->text() == searching)
            m_statusLabel->clear();
        if (!r.ok() && !m_logScope.isEmpty()) { // the branch is gone
            setLogScope(QString());
            return;
        }
        applyHistory(r.ok() ? r.out : QByteArray());
        m_logKey = key;
    });
}

void MainWindow::applyHistory(const QByteArray &raw)
{
    QVector<CommitInfo> commits = GitParse::log(raw);
    // Includes decorations, so a new tag or a moved branch also refreshes the list.
    const QString key = commits.isEmpty() ? QStringLiteral("empty") : QString::number(qHash(raw)) + QLatin1Char(':') + QString::number(raw.size());
    if (key == m_historyKey) {
        m_commitHeader->updateTimes(); // same commits, but time has passed
        return;
    }
    m_historyKey = key;
    m_commits = std::move(commits);

    QSignalBlocker block(m_historyList);
    m_historyList->clear();
    QListWidgetItem *toSelect = nullptr;
    for (const CommitInfo &c : std::as_const(m_commits)) {
        QListWidgetItem *item = makeCommitItem(c);
        m_historyList->addItem(item);
        if (c.sha == m_selectedCommit)
            toSelect = item;
    }
    if (!toSelect && m_historyList->count() > 0)
        toSelect = m_historyList->item(0);
    if (toSelect)
        m_historyList->setCurrentItem(toSelect);
    applyHistoryFilter();
    if (!m_pendingCommit.isEmpty() && !selectPendingCommit()) {
        m_statusLabel->setText(tr("Commit %1 is not among the latest %2 commits").arg(m_pendingCommit.left(8)).arg(m_commits.size()));
        m_pendingCommit.clear();
    }
    block.unblock();
    if (m_tabs->currentIndex() == 1)
        onCommitSelected(); // selection was set with signals blocked
}

void MainWindow::applyHistoryFilter()
{
    const QString text = m_historySearch->text().trimmed();
    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int i = 0; i < m_historyList->count(); ++i) {
        QListWidgetItem *it = m_historyList->item(i);
        bool match = true;
        for (const QString &w : words) {
            if (!it->text().contains(w, Qt::CaseInsensitive) && !it->data(CommitDelegate::AuthorRole).toString().contains(w, Qt::CaseInsensitive)
                && !it->data(CommitDelegate::ShaRole).toString().startsWith(w, Qt::CaseInsensitive)
                && !it->toolTip().contains(w, Qt::CaseInsensitive)) {
                match = false;
                break;
            }
        }
        it->setHidden(!match);
    }
    // Reordering needs every commit in sight.
    m_historyList->setDragEnabled(words.isEmpty() && plainLog());
    applyGraph();
}

// Lanes only make sense when every commit in between is listed.
void MainWindow::applyGraph()
{
    const bool wanted = m_actGraph->isChecked() && !m_logFilter.active() && m_historySearch->text().trimmed().isEmpty();
    int lanes = 0;
    const QVector<GraphRow> rows = wanted ? buildCommitGraph(m_commits, &lanes) : QVector<GraphRow>();
    for (int i = 0; i < m_historyList->count(); ++i)
        m_historyList->item(i)->setData(CommitDelegate::GraphRole,
                                        lanes > 1 && i < rows.size() ? QVariant::fromValue(rows[i]) : QVariant());
}

// Selects a commit in the History list, widening what the list shows when it is not there.
void MainWindow::showCommit(const QString &sha)
{
    m_tabs->setCurrentIndex(1);
    raise();
    activateWindow();
    m_historySearch->clear();
    m_pendingCommit = sha;
    if (selectPendingCommit())
        return;
    m_logFilter = LogFilter();
    m_logScope = kAllBranches;
    reloadLog();
}

bool MainWindow::selectPendingCommit()
{
    for (int i = 0; i < m_historyList->count(); ++i) {
        QListWidgetItem *it = m_historyList->item(i);
        if (it->data(CommitDelegate::ShaRole).toString() != m_pendingCommit)
            continue;
        m_pendingCommit.clear();
        m_historyList->setCurrentItem(it, QItemSelectionModel::ClearAndSelect);
        m_historyList->scrollToItem(it, QAbstractItemView::PositionAtCenter);
        return true;
    }
    return false;
}

// Holding an arrow key runs through many commits: show the first at once, then only where it stops.
void MainWindow::onHistorySelectionChanged()
{
    const bool quick = m_lastSelect.isValid() && m_lastSelect.elapsed() < 120;
    m_lastSelect.restart();
    if (quick) {
        m_selectTimer->start();
        return;
    }
    m_selectTimer->stop();
    onCommitSelected();
}

void MainWindow::onCommitSelected()
{
    if (m_tabs->currentIndex() != 1)
        return;
    const auto sel = m_historyList->selectedItems();
    if (sel.isEmpty()) {
        m_commitFiles->clear();
        m_commitHeaderScroll->hide();
        m_diff->setMessage(m_commits.isEmpty() ? (plainLog() ? tr("No commits yet") : tr("No commit matches")) : tr("Select a commit to see its changes"));
        return;
    }
    QListWidgetItem *shown = m_historyList->currentItem();
    if (!shown || !shown->isSelected())
        shown = sel.first();
    const QString sha = shown->data(kRoleIndex).toString();
    const bool sameCommit = (sha == m_selectedCommit) && m_commitFiles->count() > 0;
    m_selectedCommit = sha;
    const quint64 token = ++m_diffToken;
    const QString repo = m_repo;

    m_git->run(repo, QStringList{QStringLiteral("show")} + CommitDetails::formatArgs() + QStringList{sha, QStringLiteral("--")},
               [this, sha, repo](const GitResult &r) {
                   if (sha != m_selectedCommit || repo != m_repo || m_tabs->currentIndex() != 1)
                       return;
                   if (r.ok()) {
                       m_commitHeader->setCommit(CommitDetails::parse(r.out));
                       m_commitHeaderScroll->show();
                   }
               });
    // The commit's changes only: the message is shown above in the commit header.
    m_git->run(repo, QStringList{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-M"),
                      QStringLiteral("--diff-merges=first-parent"), QStringLiteral("--format="), QStringLiteral("-p"),
                      QStringLiteral("--submodule=log")} + DiffView::gitDiffOptions() + QStringList{sha},
               [this, token, repo](const GitResult &r) {
                   if (token != m_diffToken || repo != m_repo)
                       return;
                   if (r.ok())
                       m_diff->setDiff(r.outText());
                   else
                       m_diff->setMessage(r.errorText());
               });

    if (sameCommit)
        return;
    m_commitFiles->clear();
    m_git->run(repo, {QStringLiteral("show"), QStringLiteral("--format="), QStringLiteral("-M"), QStringLiteral("--diff-merges=first-parent"),
                      QStringLiteral("--name-status"), QStringLiteral("-z"), sha},
               [this, sha, repo](const GitResult &r) {
                   if (sha != m_selectedCommit || repo != m_repo)
                       return;
                   m_commitFileChanges = GitParse::nameStatus(r.out);
                   populateCommitFiles();
               });
}

void MainWindow::onCommitFileSelected()
{
    const auto sel = m_commitFiles->selectedItems();
    if (sel.isEmpty() || m_selectedCommit.isEmpty())
        return;
    const QString path = sel.first()->data(kRoleIndex).toString();
    const QString orig = sel.first()->data(kRoleOrig).toString();
    if (ImageDiffView::isImagePath(path)) {
        const QChar st = sel.first()->data(Qt::UserRole + 2).toChar();
        const QString before = st == QLatin1Char('A') ? QString()
                                                      : m_selectedCommit + QStringLiteral("^:") + (orig.isEmpty() ? path : orig);
        const QString after = st == QLatin1Char('D') ? QString() : m_selectedCommit + QLatin1Char(':') + path;
        showImageDiff(before, after, QString(), path, ++m_diffToken);
        return;
    }
    QStringList args{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-M"),
                     QStringLiteral("--diff-merges=first-parent"), QStringLiteral("--format="), QStringLiteral("--submodule=log")};
    args << DiffView::gitDiffOptions() << m_selectedCommit << QStringLiteral("--");
    if (!orig.isEmpty())
        args << orig;
    args << path;
    const quint64 token = ++m_diffToken;
    const QString repo = m_repo;
    m_git->run(repo, args, [this, token, repo](const GitResult &r) {
        if (token != m_diffToken || repo != m_repo)
            return;
        if (!r.ok())
            m_diff->setMessage(r.errorText());
        else if (const QString special = describeSpecialDiff(r.outText()); !special.isEmpty())
            m_diff->setMessage(special);
        else
            m_diff->setDiff(r.outText());
    });
}

void MainWindow::populateCommitFiles()
{
    QString selected;
    if (const auto sel = m_commitFiles->selectedItems(); !sel.isEmpty())
        selected = sel.first()->data(kRoleIndex).toString();
    QSignalBlocker block(m_commitFiles);
    m_commitFiles->clear();
    QStringList paths;
    for (const FileChange &c : std::as_const(m_commitFileChanges))
        paths << c.path;
    QListWidgetItem *toSelect = nullptr;
    fillFileList(m_commitFiles, paths, m_groupByFolder, m_collapsedCommit, false, [&](int i) {
        const FileChange &c = m_commitFileChanges[i];
        auto *item = new QListWidgetItem(statusIcon(c), displayPath(c));
        item->setData(kRoleIndex, c.path);
        item->setData(kRoleOrig, c.origPath);
        item->setData(Qt::UserRole + 2, QChar::fromLatin1(c.x));
        item->setToolTip(displayPath(c));
        if (!selected.isEmpty() && c.path == selected)
            toSelect = item;
        return item;
    });
    if (toSelect)
        m_commitFiles->setCurrentItem(toSelect);
    const int n = int(m_commitFileChanges.size());
    m_commitFilesLabel->setText(n == 0 ? QString() : n == 1 ? tr("1 file changed") : tr("%1 files changed").arg(n));
}

void MainWindow::historyContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_historyList->itemAt(pos);
    if (!item)
        return;
    const QString sha = item->data(kRoleIndex).toString();
    QMenu menu(this);
    auto anyMerge = [this](const QStringList &shas) { // a merge has no patch
        return std::any_of(m_commits.cbegin(), m_commits.cend(), [&](const CommitInfo &c) { return c.parents.size() > 1 && shas.contains(c.sha); });
    };
    const auto selected = m_historyList->selectedItems();
    if (selected.size() > 1 && selected.contains(item)) {
        QStringList shas;
        for (QListWidgetItem *it : selected)
            shas << it->data(kRoleIndex).toString();
        menu.addAction(tr("Squash %n commits…", nullptr, int(shas.size())), this, [this, shas] { squashCommits(shas); })
            ->setEnabled(m_operation == Operation::None && plainLog());
        menu.addAction(tr("Drop %1 commits…").arg(shas.size()), this, [this, shas] { dropCommits(shas); })->setEnabled(m_operation == Operation::None);
        if (!m_logScope.isEmpty())
            menu.addAction(tr("Cherry-pick %1 commits…").arg(shas.size()), this, [this, shas] { cherryPickCommits(shas); })
                ->setEnabled(m_operation == Operation::None);
        menu.addAction(tr("Save as patch…"), this, [this, shas] { saveCommitsPatch(shas); })->setEnabled(!anyMerge(shas));
        menu.addAction(tr("Copy SHAs"), this, [shas] { QGuiApplication::clipboard()->setText(shas.join(QLatin1Char('\n'))); });
        menu.exec(m_historyList->viewport()->mapToGlobal(pos));
        return;
    }
    menu.addAction(tr("Copy SHA"), this, [sha] { QGuiApplication::clipboard()->setText(sha); });
    menu.addAction(tr("Check out this commit…"), this, [this, sha, subject = item->text()] { checkoutCommit(sha, subject); })
        ->setEnabled(m_operation == Operation::None && !(m_branch.isEmpty() && sha == m_headSha)); // already there
    menu.addAction(tr("Create branch from this commit…"), this, [this, sha] { newBranch(sha); });
    menu.addAction(tr("Create tag…"), this, [this, sha] { createTag(sha); });
    menu.addAction(tr("Save as patch…"), this, [this, sha] { saveCommitsPatch({sha}); })->setEnabled(!anyMerge({sha}));
    QStringList tags;
    for (const QString &ref : item->data(CommitDelegate::RefsRole).toStringList())
        if (ref.startsWith(QLatin1String("tag: ")))
            tags << ref.mid(5);
    for (const QString &tag : std::as_const(tags)) {
        auto *sub = menu.addMenu(tr("Tag %1").arg(tag));
        sub->addAction(tr("Push to %1").arg(remoteName()), this, [this, tag] { pushTag(tag); })->setEnabled(!m_remotes.isEmpty());
        sub->addAction(tr("Delete…"), this, [this, tag] { deleteTag(tag); });
    }
    menu.addSeparator();
    if (sha == m_headSha && m_operation == Operation::None) {
        menu.addAction(tr("Amend this commit…"), this, [this] {
            m_tabs->setCurrentIndex(0);
            m_amend->setChecked(true);
            m_summary->setFocus();
        });
        menu.addAction(tr("Undo this commit…"), this, &MainWindow::undoLastCommit);
    }
    const bool idle = m_operation == Operation::None;
    menu.addAction(tr("Edit message…"), this, [this, sha] { rewordCommit(sha); })->setEnabled(idle);
    menu.addAction(tr("Drop this commit…"), this, [this, sha] { dropCommits({sha}); })->setEnabled(idle);
    menu.addAction(tr("Reset %1 to this commit…").arg(m_branch.isEmpty() ? tr("HEAD") : m_branch), this,
                   [this, sha, subject = item->text()] { resetToCommit(sha, subject); })
        ->setEnabled(idle && sha != m_headSha);
    if (!m_logScope.isEmpty()) // on the current branch every commit is already in it
        menu.addAction(tr("Cherry-pick onto %1…").arg(m_branch.isEmpty() ? tr("HEAD") : m_branch), this, [this, sha] { cherryPickCommits({sha}); })
            ->setEnabled(idle && sha != m_headSha);
    menu.addAction(tr("Revert this commit"), this, [this, sha] {
        if (QMessageBox::question(this, tr("Revert commit"), tr("Create a new commit that undoes %1?").arg(sha.left(8)))
            == QMessageBox::Yes)
            runOp(tr("Reverting %1").arg(sha.left(8)), m_repo, {QStringLiteral("revert"), QStringLiteral("--no-edit"), sha});
    });
    menu.exec(m_historyList->viewport()->mapToGlobal(pos));
}
