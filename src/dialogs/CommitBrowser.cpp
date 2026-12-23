#include "dialogs/CommitBrowser.h"

#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "ui/Widgets.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QVBoxLayout>

// ───────────────────────────── one file in one commit ─────────────────────────────

void showFileCommit(GitRunner *git, const QString &repo, DiffView *diff, const QString &sha, const FileChange &file,
                    std::function<bool()> stillWanted)
{
    const QString oldPath = file.origPath.isEmpty() ? file.path : file.origPath;
    if (ImageDiffView::isImagePath(file.path)) {
        git->run(repo, {QStringLiteral("cat-file"), QStringLiteral("blob"), sha + QStringLiteral("^:") + oldPath},
                 [=](const GitResult &before) { // fails for a file that is new in this commit
                     if (!stillWanted())
                         return;
                     git->run(repo, {QStringLiteral("cat-file"), QStringLiteral("blob"), sha + QLatin1Char(':') + file.path},
                              [=](const GitResult &after) {
                                  if (stillWanted())
                                      diff->setImages(before.ok() ? ImageVersion::decode(before.out, oldPath) : ImageVersion(),
                                                      after.ok() ? ImageVersion::decode(after.out, file.path) : ImageVersion());
                              });
                 });
        return;
    }
    QStringList args{QStringLiteral("--literal-pathspecs"), QStringLiteral("show"), QStringLiteral("--no-color"),
                     QStringLiteral("--no-ext-diff"), QStringLiteral("-M"), QStringLiteral("--diff-merges=first-parent"),
                     QStringLiteral("--format="), QStringLiteral("--submodule=log")};
    args += DiffView::gitDiffOptions();
    args << sha << QStringLiteral("--");
    if (oldPath != file.path)
        args << oldPath;
    args << file.path;
    git->run(repo, args, [=](const GitResult &r) {
        if (!stillWanted())
            return;
        if (!r.ok())
            diff->setMessage(r.errorText());
        else if (r.out.isEmpty())
            diff->setMessage(QObject::tr("No changes to show"));
        else
            diff->setDiff(r.outText());
    });
}

// ───────────────────────────── CommitBrowser ─────────────────────────────

CommitBrowser::CommitBrowser(GitRunner *git, const QString &repo, QWidget *parent)
    : QSplitter(parent)
    , m_git(git)
    , m_repo(repo)
    , m_list(new QListWidget)
    , m_diff(new DiffView)
{
    setChildrenCollapsible(false);
    m_list->setItemDelegate(new CommitDelegate(m_list));
    m_list->setUniformItemSizes(true);
    m_list->setMouseTracking(true);
    addWidget(m_list);
    addWidget(m_diff);
    setStretchFactor(1, 1);
    setSizes({340, 660});
    connect(m_list, &QListWidget::currentItemChanged, this, &CommitBrowser::showCurrent);
    connect(m_diff, &DiffView::optionsChanged, this, &CommitBrowser::showCurrent);
}

QString CommitBrowser::currentSha() const
{
    const QListWidgetItem *it = m_list->currentItem();
    return it ? it->data(CommitDelegate::ShaRole).toString() : QString();
}

void CommitBrowser::setMessage(const QString &text)
{
    ++m_token;
    m_diff->setMessage(text);
}

void CommitBrowser::setCommits(const QVector<CommitInfo> &commits)
{
    m_files.clear();
    m_list->clear();
    for (const CommitInfo &c : commits)
        m_list->addItem(makeCommitItem(c));
    if (!commits.isEmpty())
        m_list->setCurrentRow(0);
}

void CommitBrowser::setFileCommits(const QVector<FileCommit> &commits)
{
    m_list->clear();
    m_files.clear();
    for (const FileCommit &c : commits) {
        m_files.insert(c.commit.sha, c.change);
        m_list->addItem(makeCommitItem(c.commit));
    }
    if (!commits.isEmpty())
        m_list->setCurrentRow(0);
}

void CommitBrowser::showCurrent()
{
    const QString sha = currentSha();
    const quint64 token = ++m_token;
    if (sha.isEmpty())
        return;
    auto wanted = [self = QPointer<CommitBrowser>(this), token] { return self && self->m_token == token; };
    if (const auto it = m_files.constFind(sha); it != m_files.constEnd()) {
        showFileCommit(m_git, m_repo, m_diff, sha, *it, wanted);
        return;
    }
    m_git->run(m_repo, QStringList{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-M"),
                                   QStringLiteral("--diff-merges=first-parent"), QStringLiteral("--format="), QStringLiteral("-p"),
                                   QStringLiteral("--submodule=log")} + DiffView::gitDiffOptions() + QStringList{sha},
               [this, wanted](const GitResult &r) {
                   if (!wanted())
                       return;
                   if (r.ok() && !r.out.isEmpty())
                       m_diff->setDiff(r.outText());
                   else
                       m_diff->setMessage(r.ok() ? tr("No changes to show") : r.errorText());
               });
}

// ───────────────────────────── FileHistoryDialog ─────────────────────────────

FileHistoryDialog::FileHistoryDialog(GitRunner *git, const QString &repo, const QString &path, const QString &rev,
                                     const FileWindowActions &actions, QWidget *parent)
    : QDialog(parent, Qt::Window)
    , m_actions(actions)
    , m_browser(new CommitBrowser(git, repo))
{
    setObjectName(QStringLiteral("fileHistory"));
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("History of %1").arg(path));
    resize(1040, 640);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(m_browser);
    m_browser->setMessage(tr("Loading…"));
    m_browser->list()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_browser->list(), &QListWidget::customContextMenuRequested, this, &FileHistoryDialog::contextMenu);

    git->run(repo, {QStringLiteral("--literal-pathspecs"), QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("1000"),
                    QStringLiteral("--follow"), QStringLiteral("-M"), QStringLiteral("--name-status"), QStringLiteral("-z"),
                    QString::fromLatin1(GitParse::kLogFormat), rev.isEmpty() ? QStringLiteral("HEAD") : rev, QStringLiteral("--"), path},
             [self = QPointer<FileHistoryDialog>(this)](const GitResult &r) {
                 if (!self)
                     return;
                 const QVector<FileCommit> commits = GitParse::fileLog(r.out);
                 if (!r.ok())
                     self->m_browser->setMessage(r.errorText());
                 else if (commits.isEmpty())
                     self->m_browser->setMessage(tr("No commit has changed this file yet"));
                 else
                     self->m_browser->setFileCommits(commits);
             });
}

void FileHistoryDialog::contextMenu(const QPoint &pos)
{
    if (!m_browser->list()->itemAt(pos))
        return;
    const QString sha = m_browser->currentSha();
    const FileChange file = m_browser->currentFile();
    QMenu menu(this);
    menu.addAction(tr("Show in History"), this, [this, sha] { m_actions.showInHistory(sha); });
    menu.addAction(tr("Annotate this version"), this, [this, sha, file] { m_actions.annotate(sha, file.path); })->setEnabled(!file.isDeleted());
    menu.addAction(tr("Restore this version…"), this, [this, sha, file] { m_actions.restore(sha, file.path); })->setEnabled(!file.isDeleted());
    menu.addSeparator();
    menu.addAction(tr("Copy SHA"), this, [sha] { QGuiApplication::clipboard()->setText(sha); });
    menu.exec(m_browser->list()->viewport()->mapToGlobal(pos));
}
