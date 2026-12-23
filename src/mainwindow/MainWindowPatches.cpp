// Patch files: saving changes or commits as one, and applying one.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "git/Patch.h"
#include "mainwindow/MainWindowShared.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <memory>

namespace {
constexpr qint64 kMaxPatchBytes = 64 * 1024 * 1024;

const char kFolderKey[] = "patchFolder";

QString patchFolder()
{
    const QString last = QSettings().value(QLatin1String(kFolderKey)).toString();
    return !last.isEmpty() && QDir(last).exists() ? last : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

void rememberFolder(const QString &file)
{
    QSettings().setValue(QLatin1String(kFolderKey), QFileInfo(file).absolutePath());
}

// The same patch whatever the user's diff settings are, so that it applies elsewhere.
const QStringList kPatchFormat{QStringLiteral("--binary"), QStringLiteral("-M"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"),
                               QStringLiteral("--no-textconv"), QStringLiteral("--submodule=short"), QStringLiteral("--src-prefix=a/"),
                               QStringLiteral("--dst-prefix=b/")};
} // namespace

// Writes a patch to `file`, or asks where to when it is empty.
void MainWindow::writePatch(const QByteArray &patch, const QString &suggestedName, QString file)
{
    if (file.isEmpty()) {
        file = QFileDialog::getSaveFileName(this, tr("Save patch"), QDir(patchFolder()).filePath(suggestedName),
                                            tr("Patches (*.patch *.diff)") + QStringLiteral(";;") + tr("All files (*)"));
        if (file.isEmpty())
            return;
        rememberFolder(file);
    }
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(patch) != patch.size() || !f.commit()) {
        showError(tr("Save patch"), tr("Cannot write %1:\n%2").arg(QDir::toNativeSeparators(file), f.errorString()));
        return;
    }
    m_statusLabel->setText(tr("Patch saved: %1").arg(QDir::toNativeSeparators(file)));
}

// Uncommitted changes of these files, new and deleted ones included.
void MainWindow::saveChangesPatch(const QStringList &paths, const QString &file)
{
    QStringList full;
    for (const FileChange &c : std::as_const(m_changes)) {
        if (!paths.contains(c.path))
            continue;
        if (c.isConflicted()) {
            showError(tr("Save patch"), tr("%1 has conflicts. Resolve them first.").arg(c.path));
            return;
        }
        full << c.path;
        if (!c.origPath.isEmpty() && c.isRenamed())
            full << c.origPath;
    }
    if (full.isEmpty())
        return;
    // `git diff` leaves out new files, so the changes are collected in an index of their own; the real one is not touched.
    auto dir = std::make_shared<QTemporaryDir>();
    if (!dir->isValid()) {
        showError(tr("Save patch"), dir->errorString());
        return;
    }
    const QHash<QString, QString> env{{QStringLiteral("GIT_INDEX_FILE"), dir->filePath(QStringLiteral("index"))}};
    const QString repo = m_repo;
    const QString name = full.size() == 1 ? PatchInfo::fileName(QFileInfo(full.first()).fileName())
                                          : PatchInfo::fileName(QFileInfo(repo).fileName() + QStringLiteral("-changes"));
    auto failed = [this](const GitResult &r) {
        if (!r.ok())
            showError(tr("Save patch"), r.errorText());
        return !r.ok();
    };
    auto collect = [this, repo, env, dir, full, name, file, failed] {
        m_git->run(repo, {QStringLiteral("--literal-pathspecs"), QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("-f"),
                          QStringLiteral("--pathspec-from-file=-"), QStringLiteral("--pathspec-file-nul")},
                   [this, repo, env, dir, name, file, failed](const GitResult &added) {
                       if (failed(added))
                           return;
                       m_git->run(repo, QStringList{QStringLiteral("diff"), QStringLiteral("--cached")} + kPatchFormat,
                                  [this, dir, name, file, failed](const GitResult &r) {
                                      if (failed(r))
                                          return;
                                      if (r.out.isEmpty())
                                          showError(tr("Save patch"), tr("There are no changes to save."));
                                      else
                                          writePatch(r.out, name, file);
                                  }, {}, false, env);
                   }, nulJoin(full), false, env);
    };
    if (!m_hasHead) {
        collect();
        return;
    }
    m_git->run(repo, {QStringLiteral("read-tree"), QStringLiteral("HEAD")}, [collect, failed](const GitResult &r) {
        if (!failed(r))
            collect();
    }, {}, false, env);
}

// Commits with their messages and authors, oldest first, the way `git am` reads them.
void MainWindow::saveCommitsPatch(const QStringList &shas, const QString &file)
{
    QStringList ordered; // newest first, as listed
    QString subject;
    for (const CommitInfo &c : std::as_const(m_commits))
        if (shas.contains(c.sha)) {
            ordered << c.sha;
            subject = c.subject;
        }
    if (ordered.isEmpty())
        return;
    // Given a single commit, format-patch takes the ones after it, unless told how many to write.
    const QString which = ordered.size() == 1 ? QStringLiteral("-1") : QStringLiteral("--no-walk=unsorted");
    m_git->run(m_repo, QStringList{QStringLiteral("format-patch"), QStringLiteral("--stdout"), which, QStringLiteral("-N"),
                                   QStringLiteral("--no-attach"), QStringLiteral("--no-cover-letter"),
                                   QStringLiteral("--subject-prefix=PATCH")} + kPatchFormat + ordered,
               [this, file, name = PatchInfo::fileName(subject)](const GitResult &r) {
                   if (!r.ok())
                       showError(tr("Save patch"), r.errorText());
                   else if (r.out.isEmpty())
                       showError(tr("Save patch"), tr("There are no changes to save."));
                   else
                       writePatch(r.out, name, file);
               });
}

void MainWindow::choosePatch()
{
    if (m_repo.isEmpty())
        return;
    const QString file = QFileDialog::getOpenFileName(this, tr("Apply patch"), patchFolder(),
                                                      tr("Patches (*.patch *.diff *.eml *.mbox)") + QStringLiteral(";;") + tr("All files (*)"));
    if (file.isEmpty())
        return;
    rememberFolder(file);
    applyPatch(file);
}

// Shows what the patch changes, then applies it: to the files only, or as the commits it was made from.
void MainWindow::applyPatch(const QString &file)
{
    const QString title = tr("Apply patch");
    if (m_operation != Operation::None) {
        showError(title, tr("Finish or abort the operation in progress first."));
        return;
    }
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        showError(title, tr("Cannot read %1:\n%2").arg(QDir::toNativeSeparators(file), f.errorString()));
        return;
    }
    if (f.size() > kMaxPatchBytes) {
        showError(title, tr("%1 is too large.").arg(QFileInfo(file).fileName()));
        return;
    }
    const QByteArray raw = f.readAll();
    const PatchInfo info = PatchInfo::parse(raw);
    if (info.files == 0) {
        showError(title, tr("%1 is not a patch.").arg(QFileInfo(file).fileName()));
        return;
    }

    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("applyPatch"));
    dlg.setWindowTitle(title);
    dlg.resize(900, 600);
    auto *v = new QVBoxLayout(&dlg);
    QStringList about{QFileInfo(file).fileName() + QStringLiteral("  ·  ")
                      + (info.files == 1 ? tr("1 file changed") : tr("%1 files changed").arg(info.files))};
    for (int i = 0; i < info.subjects.size() && i < 6; ++i)
        about << (i == 5 && info.subjects.size() > 6 ? tr("and %1 more commits").arg(info.subjects.size() - 5)
                                                     : QStringLiteral("•  ") + info.subjects[i].left(200));
    auto *label = new QLabel(about.join(QLatin1Char('\n')));
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    v->addWidget(label);
    auto *diff = new DiffView;
    diff->setSplit(m_diff->isSplit());
    diff->setDiff(info.diff);
    v->addWidget(diff, 1);
    auto *commit = new QCheckBox(info.subjects.size() == 1 ? tr("Create the commit, with its message and author")
                                                            : tr("Create the %1 commits, with their messages and authors").arg(info.subjects.size()));
    commit->setObjectName(QStringLiteral("patchCommits"));
    commit->setVisible(!info.subjects.isEmpty() && m_hasHead);
    commit->setChecked(!info.subjects.isEmpty() && m_hasHead);
    v->addWidget(commit);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    QPushButton *ok = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    ok->setObjectName(QStringLiteral("primary"));
    ok->setDefault(true);
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    ok->setFocus();
    const QString repo = m_repo;
    if (dlg.exec() != QDialog::Accepted || repo != m_repo)
        return;

    const bool asCommits = commit->isChecked();
    // Never abort a session that somebody else started.
    if (asCommits && QDir(m_gitDir).exists(QStringLiteral("rebase-apply"))) {
        showError(title, tr("Finish or abort the operation in progress first."));
        return;
    }
    // --keep-cr: otherwise git drops the CR of every line, and patches to files with CRLF line ends do not apply.
    const QStringList args = asCommits ? QStringList{QStringLiteral("am"), QStringLiteral("--3way"), QStringLiteral("--keep-non-patch"),
                                                     info.crlfMail ? QStringLiteral("--no-keep-cr") : QStringLiteral("--keep-cr"),
                                                     QStringLiteral("--whitespace=nowarn")}
                                       : QStringList{QStringLiteral("apply"), QStringLiteral("--whitespace=nowarn"), QStringLiteral("-")};
    ++m_opsRunning;
    updateSyncButton();
    m_statusLabel->setText(tr("Applying the patch…"));
    auto finish = [this, repo](const QString &status) {
        --m_opsRunning;
        m_statusLabel->setText(status);
        updateSyncButton();
        if (repo == m_repo)
            refresh();
    };
    m_git->run(repo, args, [this, repo, gitDir = m_gitDir, title, asCommits, finish](const GitResult &r) {
        if (r.ok()) {
            if (!asCommits && repo == m_repo)
                m_tabs->setCurrentIndex(0);
            finish(asCommits ? tr("Patch applied and committed") : tr("Patch applied"));
            return;
        }
        QStringList lines;
        for (const QString &l : r.errorText().split(QLatin1Char('\n')))
            if (!l.startsWith(QLatin1String("hint:")))
                lines << l;
        QString why = lines.join(QLatin1Char('\n'));
        if (why.contains(QLatin1String("Dirty index")))
            why = tr("Some changes are already staged. Commit or stash them first.");
        auto report = [this, title, why, finish](bool undone) {
            finish(tr("The patch was not applied"));
            showError(title, (undone ? tr("The patch does not apply here. Nothing was changed.")
                                     : tr("The patch does not apply here, and undoing it failed. Run \"git am --abort\" in a terminal."))
                                 + QStringLiteral("\n\n") + why);
        };
        if (!asCommits || !QDir(gitDir).exists(QStringLiteral("rebase-apply"))) { // `git apply` changes all files or none
            report(true);
            return;
        }
        m_git->run(repo, {QStringLiteral("am"), QStringLiteral("--abort")}, [report](const GitResult &aborted) { report(aborted.ok()); });
    }, raw, true);
}
