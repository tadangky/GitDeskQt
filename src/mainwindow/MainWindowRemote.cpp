// Fetch, pull, push and the hosting service.

#include "mainwindow/MainWindow.h"

#include "dialogs/CommitBrowser.h"
#include "git/GitRunner.h"
#include "hosting/Hosting.h"
#include "hosting/HostingDialogs.h"
#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

QString MainWindow::remoteName() const
{
    if (m_remotes.contains(QStringLiteral("origin")))
        return QStringLiteral("origin");
    return m_remotes.value(0);
}

void MainWindow::updateSyncButton()
{
    if (m_repo.isEmpty()) {
        m_syncMode = SyncMode::None;
        m_syncButton->setIconKind(Icons::Fetch);
        m_syncButton->setTitle(tr("Fetch"));
        m_syncButton->setSubtitle(tr("No repository"));
        m_syncButton->setEnabled(false);
        return;
    }
    m_syncButton->setEnabled(m_opsRunning == 0);

    QString lastFetched = tr("Never fetched");
    if (!m_gitDir.isEmpty()) {
        const QFileInfo fh(QDir(m_gitDir).filePath(QStringLiteral("FETCH_HEAD")));
        if (fh.exists())
            lastFetched = tr("Last fetched %1").arg(GitParse::relativeTime(fh.lastModified().toString(Qt::ISODate)));
    }

    if (m_remotes.isEmpty()) {
        m_syncMode = SyncMode::AddRemote;
        m_syncButton->setIconKind(Icons::Remote);
        m_syncButton->setTitle(tr("Add remote"));
        m_syncButton->setSubtitle(tr("Connect this repository to a server"));
    } else if (m_hasHead && !m_hasUpstream && !m_branch.isEmpty()) {
        m_syncMode = SyncMode::Publish;
        m_syncButton->setIconKind(Icons::Publish);
        m_syncButton->setTitle(tr("Publish branch"));
        m_syncButton->setSubtitle(tr("Push %1 to %2").arg(m_branch, remoteName()));
    } else if (m_behind > 0) {
        m_syncMode = SyncMode::Pull;
        m_syncButton->setIconKind(Icons::Pull);
        QString t = tr("Pull %1").arg(remoteName());
        m_syncButton->setTitle(t + QStringLiteral("   \u2193%1").arg(m_behind)
                               + (m_ahead > 0 ? QStringLiteral(" \u2191%1").arg(m_ahead) : QString()));
        m_syncButton->setSubtitle(lastFetched);
    } else if (m_ahead > 0) {
        m_syncMode = SyncMode::Push;
        m_syncButton->setIconKind(Icons::Push);
        m_syncButton->setTitle(tr("Push %1").arg(remoteName()) + QStringLiteral("   \u2191%1").arg(m_ahead));
        m_syncButton->setSubtitle(lastFetched);
    } else {
        m_syncMode = SyncMode::Fetch;
        m_syncButton->setIconKind(Icons::Fetch);
        m_syncButton->setTitle(tr("Fetch %1").arg(remoteName()));
        m_syncButton->setSubtitle(lastFetched);
    }
    if (m_opsRunning > 0)
        m_syncButton->setSubtitle(tr("Working…"));
}

void MainWindow::syncPrimary()
{
    switch (m_syncMode) {
    case SyncMode::AddRemote:
        withAccounts([this] {
            if (!AccountStore::instance().accounts().isEmpty())
                publishToHosting();
            else
                addRemote();
        });
        break;
    case SyncMode::Publish:
    case SyncMode::Push: push(); break;
    case SyncMode::Pull: pull(); break;
    case SyncMode::Fetch: fetch(); break;
    case SyncMode::None: break;
    }
}

void MainWindow::fetch()
{
    if (m_remotes.isEmpty()) {
        addRemote();
        return;
    }
    runOp(tr("Fetching %1").arg(remoteName()), m_repo,
          {QStringLiteral("fetch"), QStringLiteral("--prune"), QStringLiteral("--progress"), remoteName()});
}

void MainWindow::pull()
{
    // Without pull.rebase / pull.ff git refuses to pull into a branch that has its own new commits
    // ("Need to specify how to reconcile divergent branches"). Then merge, like GitHub Desktop does;
    // a configured preference is left to git.
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("config"), QStringLiteral("--get-regexp"), QStringLiteral("^pull\\.(rebase|ff)$")},
               [this, repo](const GitResult &cfg) {
                   QStringList args{QStringLiteral("pull"), QStringLiteral("--progress")};
                   if (cfg.outText().trimmed().isEmpty())
                       args << QStringLiteral("--no-rebase");
                   runOp(tr("Pulling"), repo, args);
               });
}

void MainWindow::push()
{
    if (m_remotes.isEmpty()) {
        addRemote();
        return;
    }
    if (m_branch.isEmpty()) {
        QMessageBox::information(this, tr("Push"), tr("You are on a detached HEAD. Create a branch first."));
        return;
    }
    reviewPush([this] {
        if (!m_hasUpstream)
            runOp(tr("Publishing %1").arg(m_branch), m_repo,
                  {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), remoteName(), m_branch});
        else
            runOp(tr("Pushing"), m_repo, {QStringLiteral("push"), QStringLiteral("--progress")});
    });
}

// Shows the commits a push would send, then pushes. Skipped when turned off or when there is nothing to show.
void MainWindow::reviewPush(std::function<void()> go)
{
    if (!m_actReviewPush->isChecked()) {
        go();
        return;
    }
    const QString repo = m_repo, remote = remoteName();
    const bool publish = !m_hasUpstream;
    QStringList args{QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("500"), QString::fromLatin1(GitParse::kLogFormat)};
    if (publish)
        args << QStringLiteral("HEAD") << QStringLiteral("--not") << QStringLiteral("--remotes=") + remote;
    else
        args << QStringLiteral("@{upstream}..HEAD");
    m_git->run(repo, args, [this, repo, remote, publish, go](const GitResult &r) {
        if (repo != m_repo)
            return;
        const QVector<CommitInfo> commits = GitParse::log(r.out);
        if (!r.ok() || commits.isEmpty()) {
            go(); // git tells what is wrong, or that everything is up to date
            return;
        }
        QDialog dlg(this, Qt::Dialog | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint);
        dlg.setObjectName(QStringLiteral("pushReview"));
        dlg.setWindowTitle(tr("Push to %1").arg(remote));
        dlg.resize(1000, 620);
        auto *v = new QVBoxLayout(&dlg);
        const QString count = commits.size() == 1 ? tr("1 commit") : commits.size() >= 500 ? tr("500 or more commits") : tr("%1 commits").arg(commits.size());
        auto *intro = new QLabel(publish ? tr("%1 will be sent to %2, on the new branch %3.").arg(count, remote, m_branch)
                                         : tr("%1 of %2 will be sent to %3.").arg(count, m_branch, remote));
        intro->setObjectName(QStringLiteral("pushIntro"));
        intro->setTextFormat(Qt::PlainText);
        v->addWidget(intro);
        auto *browser = new CommitBrowser(m_git, repo);
        browser->setCommits(commits);
        v->addWidget(browser, 1);
        auto *row = new QHBoxLayout;
        auto *always = new QCheckBox(tr("Show this before every push"));
        always->setChecked(true);
        row->addWidget(always);
        row->addStretch(1);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Push"));
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        row->addWidget(buttons);
        v->addLayout(row);
        if (dlg.exec() != QDialog::Accepted || repo != m_repo)
            return;
        if (!always->isChecked())
            m_actReviewPush->setChecked(false);
        go();
    });
}

void MainWindow::forcePush()
{
    if (m_repo.isEmpty() || m_branch.isEmpty() || m_remotes.isEmpty())
        return;
    QMessageBox box(QMessageBox::Warning, tr("Force push"),
                    tr("Force push %1 to %2?\n\nThis replaces the branch on the server with your version. "
                       "It is refused if someone else pushed in the meantime (--force-with-lease).")
                        .arg(m_branch, remoteName()),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;
    QStringList args{QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("--force-with-lease")};
    if (!m_hasUpstream)
        args << QStringLiteral("-u") << remoteName() << m_branch;
    runOp(tr("Force pushing %1").arg(m_branch), m_repo, args);
}

void MainWindow::addRemote()
{
    bool ok = false;
    const QString url = QInputDialog::getText(this, tr("Add remote"), tr("Remote URL:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || url.isEmpty())
        return;
    const QString name = m_remotes.contains(QStringLiteral("origin"))
                             ? QInputDialog::getText(this, tr("Add remote"), tr("Remote name:"), QLineEdit::Normal, QStringLiteral("upstream"), &ok).trimmed()
                             : QStringLiteral("origin");
    if (!ok || name.isEmpty())
        return;
    runOp(tr("Adding remote %1").arg(name), m_repo, {QStringLiteral("remote"), QStringLiteral("add"), name, url});
}

void MainWindow::withAccounts(std::function<void()> then)
{
    if (!AccountStore::instance().accounts().isEmpty()) {
        then();
        return;
    }
    if (m_findingAccounts)
        return;
    m_findingAccounts = true;
    QApplication::setOverrideCursor(Qt::BusyCursor);
    QPointer<MainWindow> self(this);
    const QString repo = m_repo;
    AccountStore::instance().discover([self, repo, then](const QString &) {
        QApplication::restoreOverrideCursor();
        if (!self)
            return;
        self->m_findingAccounts = false;
        if (repo == self->m_repo)
            then();
    });
}

void MainWindow::publishToHosting()
{
    if (m_repo.isEmpty())
        return;
    withAccounts([this] { publishWithAccount(); });
}

void MainWindow::publishWithAccount()
{
    if (AccountStore::instance().accounts().isEmpty()) {
        if (QMessageBox::question(this, tr("Publish repository"),
                                  tr("No GitHub or GitLab account is connected yet.\n\nConnect one now?"))
            == QMessageBox::Yes)
            AccountsDialog(this).exec();
        if (AccountStore::instance().accounts().isEmpty())
            return;
    }
    if (m_remotes.contains(QStringLiteral("origin"))) {
        QMessageBox::information(this, tr("Publish repository"),
                                 tr("This repository already has a remote named \"origin\"."));
        return;
    }
    PublishDialog dlg(QFileInfo(m_repo).fileName(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const HostedRepo r = dlg.created();
    const QString repo = m_repo;
    runOp(tr("Adding remote origin"), repo, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), r.cloneUrl},
          [this, repo] {
              if (repo != m_repo || !m_hasHead || m_branch.isEmpty())
                  return;
              runOp(tr("Publishing %1").arg(m_branch), repo,
                    {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), QStringLiteral("origin"),
                     QStringLiteral("HEAD")});
          });
}

void MainWindow::openRemoteInBrowser(bool pullRequest)
{
    if (m_repo.isEmpty())
        return;
    if (m_remotes.isEmpty()) {
        QMessageBox::information(this, windowTitle(), tr("This repository has no remote yet."));
        return;
    }
    if (pullRequest && (m_branch.isEmpty() || !m_hasUpstream)) {
        QMessageBox::information(this, tr("Create pull request"),
                                 tr("Push (publish) the current branch first, then create the pull request."));
        return;
    }
    const QString branch = m_branch;
    m_git->run(m_repo, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--"), remoteName()},
               [this, pullRequest, branch](const GitResult &r) {
                   const RemoteUrl remote = RemoteUrl::parse(r.outText().trimmed());
                   if (!r.ok() || !remote.valid()) {
                       showError(windowTitle(), tr("Cannot work out a web address for this remote:\n%1").arg(r.outText().trimmed()));
                       return;
                   }
                   QDesktopServices::openUrl(QUrl(pullRequest ? Hosting::newPullRequestUrl(remote, branch)
                                                              : Hosting::repoWebUrl(remote)));
               });
}
