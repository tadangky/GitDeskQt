// A merge, rebase, cherry-pick or revert in progress, and its conflicts.

#include "mainwindow/MainWindow.h"

#include "dialogs/MergeEditor.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"

#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <algorithm>
#include <memory>

void MainWindow::detectOperation()
{
    Operation op = Operation::None;
    QString onto;
    if (!m_gitDir.isEmpty()) {
        const QDir g(m_gitDir);
        if (g.exists(QStringLiteral("rebase-merge")) || g.exists(QStringLiteral("rebase-apply"))) {
            op = Operation::Rebase;
            for (const char *dir : {"rebase-merge", "rebase-apply"}) {
                QFile f(g.filePath(QLatin1String(dir) + QStringLiteral("/head-name")));
                if (f.open(QIODevice::ReadOnly)) {
                    onto = QString::fromUtf8(f.readAll()).trimmed().remove(QStringLiteral("refs/heads/"));
                    break;
                }
            }
        } else if (g.exists(QStringLiteral("MERGE_HEAD"))) {
            op = Operation::Merge;
        } else if (g.exists(QStringLiteral("CHERRY_PICK_HEAD"))) {
            op = Operation::CherryPick;
        } else if (g.exists(QStringLiteral("REVERT_HEAD"))) {
            op = Operation::Revert;
        }
    }
    const bool started = (op != Operation::None && m_operation != op);
    m_operation = op;
    m_operationBranch = onto;
    if (started && op == Operation::Merge && m_summary->text().trimmed().isEmpty()) {
        QFile f(QDir(m_gitDir).filePath(QStringLiteral("MERGE_MSG")));
        if (f.open(QIODevice::ReadOnly)) {
            QStringList lines;
            for (const QString &l : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
                if (!l.startsWith(QLatin1Char('#')))
                    lines << l;
            const QStringList parts = splitMessage(lines.join(QLatin1Char('\n')));
            m_summary->setText(parts.value(0));
            m_description->setPlainText(parts.value(1));
        }
    }
    updateOperationBanner();
    updateCommitButton();
}

int MainWindow::conflictCount() const
{
    int n = 0;
    for (const FileChange &c : m_changes)
        if (c.isConflicted())
            ++n;
    return n;
}

void MainWindow::updateOperationBanner()
{
    if (m_operation == Operation::None) {
        m_opBanner->hide();
        return;
    }
    const int conflicts = conflictCount();
    QString what;
    switch (m_operation) {
    case Operation::Merge: what = tr("Merge in progress"); break;
    case Operation::Rebase:
        what = m_operationBranch.isEmpty() ? tr("Rebase in progress") : tr("Rebasing %1").arg(m_operationBranch);
        break;
    case Operation::CherryPick: what = tr("Cherry-pick in progress"); break;
    case Operation::Revert: what = tr("Revert in progress"); break;
    case Operation::None: break;
    }
    const QString state = conflicts > 0 ? tr("%n conflicted file(s) — right-click a file to resolve it.", nullptr, conflicts)
                                        : tr("All conflicts resolved.");
    m_opLabel->setText(what + QStringLiteral("\n") + state);
    m_opContinue->setText(m_operation == Operation::Merge ? tr("Commit merge") : tr("Continue"));
    m_opContinue->setEnabled(conflicts == 0);
    m_opSkip->setVisible(m_operation == Operation::Rebase || m_operation == Operation::CherryPick);
    m_opBanner->show();
}

QString MainWindow::operationGitName() const
{
    switch (m_operation) {
    case Operation::Merge: return QStringLiteral("merge");
    case Operation::Rebase: return QStringLiteral("rebase");
    case Operation::CherryPick: return QStringLiteral("cherry-pick");
    case Operation::Revert: return QStringLiteral("revert");
    case Operation::None: break;
    }
    return QString();
}

void MainWindow::continueOperation()
{
    if (m_operation == Operation::None)
        return;
    if (const int n = conflictCount(); n > 0) {
        QMessageBox::information(this, tr("Continue"), tr("Resolve the %n conflicted file(s) first.", nullptr, n));
        return;
    }
    const QString repo = m_repo;
    const QString op = operationGitName();
    // A merge is committed with the message in the commit box (prefilled from MERGE_MSG).
    auto msgFile = std::make_shared<QTemporaryFile>();
    if (m_operation == Operation::Merge && !m_summary->text().trimmed().isEmpty() && msgFile->open()) {
        QString msg = m_summary->text().trimmed();
        if (!m_description->toPlainText().trimmed().isEmpty())
            msg += QStringLiteral("\n\n") + m_description->toPlainText().trimmed();
        msgFile->write(msg.toUtf8());
        msgFile->close();
    }
    // Resolved files may have been edited after being marked; take the working tree version of tracked files.
    m_git->run(repo, {QStringLiteral("add"), QStringLiteral("-u")}, [this, repo, op, msgFile](const GitResult &r) {
        if (!r.ok()) {
            showError(tr("Continue"), r.errorText());
            return;
        }
        // core.editor=true accepts the prepared message without opening an editor.
        QStringList args{QStringLiteral("-c"), QStringLiteral("core.editor=true")};
        if (op == QLatin1String("merge") && !msgFile->fileName().isEmpty())
            args << QStringLiteral("commit") << QStringLiteral("-F") << msgFile->fileName();
        else if (op == QLatin1String("merge"))
            args << QStringLiteral("commit") << QStringLiteral("--no-edit");
        else
            args << op << QStringLiteral("--continue");
        runOp(tr("Continuing %1").arg(op), repo, args, [this, msgFile] {
            m_summary->clear();
            m_description->clear();
        });
    });
}

void MainWindow::abortOperation()
{
    if (m_operation == Operation::None)
        return;
    const QString op = operationGitName();
    QMessageBox box(QMessageBox::Warning, tr("Abort %1").arg(op),
                    tr("Abort the %1 and go back to the state before it started?\n"
                       "Conflict resolutions made so far are lost.").arg(op),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;
    runOp(tr("Aborting %1").arg(op), m_repo, {op, QStringLiteral("--abort")}, [this] {
        m_summary->clear();
        m_description->clear();
    });
}

void MainWindow::skipOperation()
{
    if (m_operation != Operation::Rebase && m_operation != Operation::CherryPick)
        return;
    const QString op = operationGitName();
    if (QMessageBox::question(this, tr("Skip commit"), tr("Skip the commit that is being applied? Its changes are dropped."))
        != QMessageBox::Yes)
        return;
    runOp(tr("Skipping commit"), m_repo, {QStringLiteral("-c"), QStringLiteral("core.editor=true"), op, QStringLiteral("--skip")});
}

// "ours" / "theirs" swap meaning during a rebase: ours is the branch being rebased onto.
QString MainWindow::sideLabel(bool ours) const
{
    if (m_operation == Operation::Rebase)
        return ours ? tr("Use the version from %1 (rebasing onto)").arg(tr("upstream"))
                    : tr("Use the version from the commit being applied");
    return ours ? tr("Use my version (current branch)") : tr("Use the incoming version");
}

void MainWindow::resolveConflict(const QString &path, ConflictResolution how)
{
    const QString repo = m_repo;
    if (how == ConflictResolution::MarkResolved) {
        QFile f(absPath(path));
        if (f.exists() && f.open(QIODevice::ReadOnly)) {
            const QByteArray data = f.read(8 * 1024 * 1024);
            if (data.contains("\n<<<<<<< ") || data.startsWith("<<<<<<< ") || data.contains("\n>>>>>>> ")) {
                QMessageBox box(QMessageBox::Warning, tr("Mark as resolved"),
                                tr("%1 still contains conflict markers (<<<<<<< / >>>>>>>).\nMark it as resolved anyway?")
                                    .arg(path),
                                QMessageBox::Yes | QMessageBox::No, this);
                box.setTextFormat(Qt::PlainText);
                box.setDefaultButton(QMessageBox::No);
                if (box.exec() != QMessageBox::Yes)
                    return;
            }
        }
        const bool exists = QFileInfo::exists(absPath(path));
        runOp(tr("Marking %1 as resolved").arg(path), repo,
              exists ? QStringList{QStringLiteral("add"), QStringLiteral("--"), path}
                     : QStringList{QStringLiteral("rm"), QStringLiteral("-q"), QStringLiteral("--"), path});
        return;
    }
    const QString side = how == ConflictResolution::Ours ? QStringLiteral("--ours") : QStringLiteral("--theirs");
    m_git->run(repo, {QStringLiteral("checkout"), side, QStringLiteral("--"), path}, [this, repo, path](const GitResult &r) {
        if (!r.ok()) {
            // That side deleted the file: resolving to it means deleting.
            if (r.errorText().contains(QLatin1String("does not have"))) {
                runOp(tr("Resolving %1 (deleted)").arg(path), repo, {QStringLiteral("rm"), QStringLiteral("-q"), QStringLiteral("--"), path});
                return;
            }
            showError(tr("Resolve conflict"), r.errorText());
            refresh();
            return;
        }
        runOp(tr("Resolving %1").arg(path), repo, {QStringLiteral("add"), QStringLiteral("--"), path});
    });
}

void MainWindow::openMergeEditor(const QString &path)
{
    const QString repo = m_repo;
    const QString title = tr("Merge %1").arg(path);
    const QStringList listArgs{QStringLiteral("--literal-pathspecs"), QStringLiteral("ls-files"), QStringLiteral("-u"), QStringLiteral("-z"),
                               QStringLiteral("--"), path};
    m_git->run(repo, listArgs, [this, repo, title, path, listArgs](const GitResult &list) {
        if (repo != m_repo)
            return;
        // "<mode> <blob> <stage>\t<path>": 1 = common ancestor, 2 = mine, 3 = theirs
        QString blobs[4];
        bool plainFile = true;
        for (const QByteArray &entry : list.out.split('\0')) {
            const QList<QByteArray> f = entry.left(entry.indexOf('\t')).split(' ');
            const int stage = f.size() == 3 ? f[2].toInt() : 0;
            if (stage < 1 || stage > 3)
                continue;
            blobs[stage] = QString::fromLatin1(f[1]);
            plainFile = plainFile && f[0].startsWith("100");
        }
        const QString file = absPath(path);
        if (blobs[2].isEmpty() || blobs[3].isEmpty() || !plainFile || QFileInfo(file).isSymLink()) {
            showError(title, tr("This conflict is not about the text of the file (one side deleted it, or it is a link or submodule). "
                                "Right-click it to choose a version."));
            return;
        }
        struct Loaded
        {
            QByteArray data[4];
            int left = 0;
            bool failed = false;
        };
        auto loaded = std::make_shared<Loaded>();
        const QByteArray stages = list.out;
        auto ready = [this, repo, title, path, file, listArgs, loaded, stages] {
            Merge::Text mine, base, theirs;
            QString why;
            if (loaded->failed || !Merge::decode(loaded->data[1], &base, &why) || !Merge::decode(loaded->data[2], &mine, &why)
                || !Merge::decode(loaded->data[3], &theirs, &why)) {
                showError(title, tr("This file cannot be merged here: %1. Right-click it to choose a version, or edit it in another program.")
                                     .arg(why.isEmpty() ? tr("its versions cannot be read") : why));
                return;
            }
            auto dir = std::make_shared<QTemporaryDir>();
            auto write = [&dir](const QString &name, const QString &text) {
                QFile f(dir->filePath(name));
                return f.open(QIODevice::WriteOnly) && f.write(text.toUtf8()) >= 0;
            };
            if (!dir->isValid() || !write(QStringLiteral("mine"), mine.text) || !write(QStringLiteral("base"), base.text)
                || !write(QStringLiteral("theirs"), theirs.text)) {
                showError(title, tr("Could not write temporary files."));
                return;
            }
            const int marker = Merge::markerSize({mine.text, base.text, theirs.text});
            m_git->run(repo,
                       {QStringLiteral("merge-file"), QStringLiteral("-p"), QStringLiteral("--diff3"), QStringLiteral("--marker-size=%1").arg(marker),
                        dir->filePath(QStringLiteral("mine")), dir->filePath(QStringLiteral("base")), dir->filePath(QStringLiteral("theirs"))},
                       [this, repo, title, path, file, listArgs, stages, mine, base, theirs, marker, dir](const GitResult &r) {
                           if (repo != m_repo)
                               return;
                           if (r.exitCode < 0 || r.exitCode > 127) { // up to 127: the number of conflicts
                               showError(title, r.errorText());
                               return;
                           }
                           const QVector<MergeChunk> chunks = Merge::parse(r.outText(), marker);
                           // The file on disk: its line ends win, and edits made there already must not vanish silently.
                           QByteArray onDisk;
                           if (QFile f(file); f.open(QIODevice::ReadOnly))
                               onDisk = f.readAll();
                           const auto conflicts = std::count_if(chunks.cbegin(), chunks.cend(), [](const MergeChunk &c) { return c.conflict; });
                           const qsizetype markers = onDisk.count("\n<<<<<<< ") + (onDisk.startsWith("<<<<<<< ") ? 1 : 0);
                           if (conflicts > 0 && markers == 0
                               && QMessageBox::question(this, title,
                                                        tr("You have already edited this file and removed its conflict markers. "
                                                           "Merge it again from the start? Your edits are replaced when you save."))
                                      != QMessageBox::Yes)
                               return;
                           const bool crlf = mine.crlf || onDisk.count("\r\n") * 2 > onDisk.count('\n');
                           Merge::Text like = mine;
                           if (mine.finalNewline != theirs.finalNewline) // whichever side changed it
                               like.finalNewline = mine.finalNewline == base.finalNewline ? theirs.finalNewline : mine.finalNewline;
                           const bool rebase = m_operation == Operation::Rebase;
                           MergeEditor editor(path, rebase ? tr("Upstream (rebasing onto)") : tr("Mine (%1)").arg(m_branch.isEmpty() ? tr("HEAD") : m_branch),
                                              rebase ? tr("Commit being applied") : tr("Incoming"), chunks, this);
                           editor.onSave = [&](const QStringList &lines) {
                               QSaveFile out(file);
                               if (!out.open(QIODevice::WriteOnly) || out.write(Merge::encode(lines, like, crlf)) < 0 || !out.commit()) {
                                   showError(title, out.errorString());
                                   return false;
                               }
                               return true;
                           };
                           if (editor.exec() != QDialog::Accepted || repo != m_repo)
                               return;
                           // Only if the conflict is still the one that was merged.
                           m_git->run(repo, listArgs, [this, repo, title, path, stages](const GitResult &now) {
                               if (repo != m_repo)
                                   return;
                               if (now.out != stages) {
                                   showError(title, tr("The conflict changed in the meantime. The merged file was saved but not marked as resolved."));
                                   refresh();
                                   return;
                               }
                               runOp(tr("Resolving %1").arg(path), repo,
                                     {QStringLiteral("--literal-pathspecs"), QStringLiteral("add"), QStringLiteral("--"), path});
                           });
                       });
        };
        for (int stage = 1; stage <= 3; ++stage)
            loaded->left += blobs[stage].isEmpty() ? 0 : 1;
        for (int stage = 1; stage <= 3; ++stage) {
            if (blobs[stage].isEmpty())
                continue; // both sides added the file: no common ancestor
            m_git->run(repo, {QStringLiteral("cat-file"), QStringLiteral("blob"), blobs[stage]}, [this, repo, stage, loaded, ready](const GitResult &r) {
                loaded->data[stage] = r.out;
                loaded->failed = loaded->failed || !r.ok();
                if (--loaded->left == 0 && repo == m_repo)
                    ready();
            });
        }
    });
}
