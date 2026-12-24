// Branches, tags and stashes.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/Widgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>
#include <QSettings>
#include <QSplitter>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
QString leftOnMessage(const QString &branch)
{
    return QStringLiteral("GitDesk Qt: changes left on ") + branch;
}
} // namespace

// Local branches first, each with where it is on a remote, then the remote branches no local one tracks.
void MainWindow::showBranchPopup()
{
    const QString heads = QStringLiteral("refs/heads/"), remotes = QStringLiteral("refs/remotes/");
    QList<QPair<QString, QString>> locals; // name, upstream ref
    QStringList remoteRefs;                // "origin/topic"
    QSet<QString> tracked;
    for (const QByteArray &line : m_refsKey.split('\n')) {
        const QStringList f = QString::fromUtf8(line).split(QLatin1Char(' '));
        if (f[0].startsWith(heads)) {
            locals.append({f[0].mid(heads.size()), f.value(2)});
            tracked.insert(f.value(2));
        } else if (f[0].startsWith(remotes) && !f[0].endsWith(QLatin1String("/HEAD"))) {
            remoteRefs << f[0].mid(remotes.size());
        }
    }

    auto header = [](const QString &text) {
        PopupList::Item i;
        i.text = text;
        i.header = true;
        return i;
    };
    QList<PopupList::Item> items{header(tr("Local branches"))};
    if (!m_branch.isEmpty() && !m_localBranches.contains(m_branch))
        items.append({m_branch, heads + m_branch, tr("Unborn branch (no commits yet)"), true, tr("no commits yet")});
    for (const auto &[name, upstream] : std::as_const(locals)) {
        QString note = tr("local only"), tip = tr("%1\nOnly on this computer: not published to a remote").arg(name);
        if (upstream.startsWith(remotes)) {
            const QString up = upstream.mid(remotes.size());
            if (remoteRefs.contains(up)) {
                note = up;
                tip = tr("%1\nTracks %2").arg(name, up);
            } else {
                note = tr("not on %1").arg(remoteOf(up));
                tip = tr("%1\nTracks %2, which does not exist (any more)").arg(name, up);
            }
        } else if (upstream.startsWith(heads)) {
            note = upstream.mid(heads.size());
            tip = tr("%1\nTracks the local branch %2").arg(name, note);
        }
        items.append({name, heads + name, tip, name == m_branch, note, Icons::Branch});
    }
    bool first = true;
    for (const QString &ref : std::as_const(remoteRefs)) {
        if (tracked.contains(remotes + ref))
            continue;
        if (first)
            items.append(header(tr("Remote branches")));
        first = false;
        const QString local = ref.mid(remoteOf(ref).size() + 1);
        items.append({ref, remotes + ref,
                      m_localBranches.contains(local) ? tr("%1\nSwitches to your local branch %2, which does not track it").arg(ref, local)
                                                      : tr("%1\nChecks it out as a new local branch %2").arg(ref, local),
                      false, QString(), Icons::Remote});
    }
    m_branchPopup->setItems(items);
    m_branchPopup->popup(m_branchButton);
}

QString MainWindow::remoteOf(const QString &ref) const
{
    QString best; // a remote's name may contain slashes
    for (const QString &r : m_remotes)
        if (r.size() > best.size() && ref.startsWith(r + QLatin1Char('/')))
            best = r;
    return best.isEmpty() ? ref.section(QLatin1Char('/'), 0, 0) : best;
}

void MainWindow::switchToRef(const QString &ref)
{
    if (ref.startsWith(QLatin1String("refs/heads/")))
        switchBranch(ref.mid(11));
    else if (ref.startsWith(QLatin1String("refs/remotes/")))
        checkoutRemoteRef(ref.mid(13));
}

// Right-click on a branch in the picker.
void MainWindow::branchContextMenu(const QString &ref, const QPoint &globalPos)
{
    QMenu menu(this);
    if (ref.startsWith(QLatin1String("refs/remotes/"))) {
        const QString local = ref.mid(14 + remoteOf(ref.mid(13)).size());
        menu.addAction(m_localBranches.contains(local) ? tr("Switch to local branch %1").arg(local) : tr("Check out as local branch %1").arg(local));
        if (menu.exec(globalPos)) {
            m_branchPopup->hide();
            switchToRef(ref);
        }
        return;
    }
    const QString name = ref.mid(11);
    const bool current = name == m_branch;
    QAction *switchTo = menu.addAction(tr("Switch to this branch"));
    switchTo->setEnabled(!current);
    QAction *rename = current ? menu.addAction(tr("Rename branch…")) : nullptr; // renameBranch() works on the current one
    menu.addSeparator();
    QAction *remove = menu.addAction(current ? tr("Delete branch… (switch to another one first)") : tr("Delete branch…"));
    remove->setEnabled(!current && m_localBranches.contains(name));
    const QAction *chosen = menu.exec(globalPos);
    if (!chosen)
        return;
    m_branchPopup->hide();
    if (chosen == switchTo)
        switchBranch(name);
    else if (chosen == rename)
        renameBranch();
    else if (chosen == remove)
        deleteBranch(name);
}

void MainWindow::switchBranch(const QString &name)
{
    if (name.isEmpty() || name == m_branch)
        return;
    if (optionLike(name)) {
        showError(tr("Switch branch"), tr("Refusing to use a branch name that starts with \"-\"."));
        return;
    }
    leaveDetachedHead(QStringLiteral("refs/heads/") + name, [this, name] { switchWithChanges(name, {QStringLiteral("switch"), name}); });
}

// Puts the working copy at one commit, without a branch ("detached HEAD").
void MainWindow::checkoutCommit(const QString &sha, const QString &subject)
{
    if (m_repo.isEmpty() || sha.isEmpty() || m_operation != Operation::None)
        return;
    const QString shortSha = sha.left(8);
    const QString confirmKey = QStringLiteral("confirmCheckoutCommit");
    if (QSettings().value(confirmKey, true).toBool()) {
        const QString repo = m_repo;
        QMessageBox box(QMessageBox::Question, tr("Check out commit"),
                        tr("Check out %1 \"%2\"?\n\n"
                           "Your files will be as they were at this commit, and History will list only the commits up to it. "
                           "You will not be on any branch.\n\n"
                           "To go back, pick a branch at the top of the window. To make changes from here, create a branch first.")
                            .arg(shortSha, subject.size() > 80 ? subject.left(79) + QChar(0x2026) : subject),
                        QMessageBox::Ok | QMessageBox::Cancel, this);
        box.setTextFormat(Qt::PlainText);
        box.button(QMessageBox::Ok)->setText(tr("Check out"));
        auto *dontAsk = new QCheckBox(tr("Don't ask again"));
        box.setCheckBox(dontAsk);
        if (box.exec() != QMessageBox::Ok || repo != m_repo)
            return;
        if (dontAsk->isChecked())
            QSettings().setValue(confirmKey, false);
    }
    const QStringList args{QStringLiteral("switch"), QStringLiteral("--detach"), sha};
    leaveDetachedHead(sha, [this, shortSha, args] { switchWithChanges(tr("commit %1").arg(shortSha), args); });
}

// Commits made without a branch are hard to find again once HEAD moves away: offers a branch for them first.
// `target` is where HEAD goes; commits it contains are not lost.
void MainWindow::leaveDetachedHead(const QString &target, std::function<void()> go)
{
    if (!m_branch.isEmpty() || !m_hasHead || m_operation != Operation::None) {
        go();
        return;
    }
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--abbrev-commit"), QStringLiteral("HEAD"), QStringLiteral("--not"),
                      QStringLiteral("--branches"), QStringLiteral("--tags"), QStringLiteral("--remotes"), target},
               [this, repo, go = std::move(go)](const GitResult &r) {
                   if (repo != m_repo)
                       return;
                   const QStringList lost = r.ok() ? r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts) : QStringList();
                   if (lost.isEmpty()) {
                       go();
                       return;
                   }
                   QMessageBox box(QMessageBox::Warning, tr("Commits without a branch"),
                                   (lost.size() == 1 ? tr("The current commit (%1) is not on any branch.").arg(lost.first().trimmed())
                                                     : tr("%1 commits, up to %2, are not on any branch.").arg(lost.size()).arg(lost.first().trimmed()))
                                       + tr("\n\nIf you leave now they will no longer be listed anywhere, and git may delete them later. "
                                            "Create a branch to keep them."),
                                   QMessageBox::Cancel, this);
                   box.setTextFormat(Qt::PlainText);
                   auto *keep = box.addButton(tr("Create branch…"), QMessageBox::AcceptRole);
                   auto *leave = box.addButton(tr("Leave them"), QMessageBox::DestructiveRole);
                   box.setDefaultButton(keep);
                   box.exec();
                   if (repo != m_repo)
                       return;
                   if (box.clickedButton() == keep)
                       newBranch(QString());
                   else if (box.clickedButton() == leave)
                       go();
               });
}

// Switches branch; with uncommitted changes, asks whether they stay on the current branch
// (stashed under its name, offered back when returning) or come along.
void MainWindow::switchWithChanges(const QString &target, const QStringList &switchArgs)
{
    const QString repo = m_repo;
    auto doSwitch = [this, repo, target, switchArgs] {
        runOp(tr("Switching to %1").arg(target), repo, switchArgs, [this, repo, target] { offerLeftChanges(repo, target); });
    };
    if (m_changes.isEmpty() || m_branch.isEmpty()) {
        doSwitch();
        return;
    }
    const QString current = m_branch;
    QDialog dlg(this);
    const bool toCommit = switchArgs.contains(QLatin1String("--detach"));
    dlg.setWindowTitle(toCommit ? tr("Check out commit") : tr("Switch branch"));
    dlg.setMinimumWidth(420);
    auto *v = new QVBoxLayout(&dlg);
    auto *text = new QLabel(m_changes.size() == 1 ? tr("You have 1 changed file on %1.").arg(current)
                                                        : tr("You have %1 changed files on %2.").arg(m_changes.size()).arg(current));
    text->setTextFormat(Qt::PlainText);
    v->addWidget(text);
    auto *leave = new QRadioButton(tr("Leave my changes on %1").arg(current));
    auto *bring = new QRadioButton(tr("Bring my changes to %1").arg(target));
    leave->setChecked(true);
    v->addWidget(leave);
    v->addWidget(bring);
    auto *hint = new QLabel(tr("Left changes are stashed and offered back when you return to %1.").arg(current));
    hint->setObjectName(QStringLiteral("muted"));
    hint->setWordWrap(true);
    v->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(toCommit ? tr("Check out") : tr("Switch branch"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (bring->isChecked()) {
        doSwitch();
        return;
    }
    runOp(tr("Leaving changes on %1").arg(current), repo,
          {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("-m"), leftOnMessage(current)}, doSwitch);
}

void MainWindow::offerLeftChanges(const QString &repo, const QString &branch)
{
    m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%s%x1f%cr")},
               [this, repo, branch](const GitResult &r) {
                   if (repo != m_repo || !r.ok())
                       return;
                   for (const QString &l : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QStringList f = l.split(QChar(0x1f));
                       if (f.size() < 3 || !f[1].endsWith(leftOnMessage(branch)))
                           continue;
                       QMessageBox box(QMessageBox::Question, tr("Changes left on %1").arg(branch),
                                       tr("You left changes on %1 (%2). Restore them now?").arg(branch, f[2]),
                                       QMessageBox::Yes | QMessageBox::No, this);
                       box.setTextFormat(Qt::PlainText);
                       if (box.exec() == QMessageBox::Yes)
                           runOp(tr("Restoring changes"), repo, {QStringLiteral("stash"), QStringLiteral("pop"), f[0]});
                       return;
                   }
               });
}

void MainWindow::newBranch(const QString &startPoint)
{
    bool ok = false;
    const QString label = startPoint.isEmpty() ? tr("New branch name (based on current branch):")
                                               : tr("New branch name (based on %1):").arg(startPoint.left(8));
    QString name = QInputDialog::getText(this, tr("New branch"), label, QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    name.replace(QLatin1Char(' '), QLatin1Char('-'));
    if (optionLike(name)) {
        showError(tr("New branch"), tr("A branch name cannot start with \"-\"."));
        return;
    }
    QStringList args{QStringLiteral("switch"), QStringLiteral("-c"), name};
    if (!startPoint.isEmpty())
        args << startPoint;
    leaveDetachedHead(startPoint.isEmpty() ? QStringLiteral("HEAD") : startPoint,
                      [this, name, args] { runOp(tr("Creating branch %1").arg(name), m_repo, args); });
}

void MainWindow::renameBranch()
{
    if (m_repo.isEmpty() || m_branch.isEmpty())
        return;
    const QString old = m_branch;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Rename branch"));
    dlg.setMinimumWidth(380);
    auto *v = new QVBoxLayout(&dlg);
    v->addWidget(new QLabel(tr("New name for %1:").arg(old)));
    auto *name = new QLineEdit(old);
    v->addWidget(name);
    auto *onRemote = new QCheckBox(tr("Also rename it on %1").arg(remoteName()));
    onRemote->setVisible(m_hasUpstream && !m_remotes.isEmpty());
    onRemote->setChecked(true);
    v->addWidget(onRemote);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Rename"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString newName = name->text().trimmed();
    newName.replace(QLatin1Char(' '), QLatin1Char('-'));
    if (newName.isEmpty() || newName == old)
        return;
    if (optionLike(newName)) {
        showError(tr("Rename branch"), tr("A branch name cannot start with \"-\"."));
        return;
    }
    const bool remote = m_hasUpstream && !m_remotes.isEmpty() && onRemote->isChecked();
    const QString repo = m_repo, rn = remoteName();
    runOp(tr("Renaming %1 to %2").arg(old, newName), repo, {QStringLiteral("branch"), QStringLiteral("-m"), old, newName},
          [this, repo, rn, old, newName, remote] {
              if (!remote)
                  return;
              runOp(tr("Publishing %1").arg(newName), repo,
                    {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), rn, newName}, [this, repo, rn, old] {
                        runOp(tr("Deleting %1 on %2").arg(old, rn), repo,
                              {QStringLiteral("push"), rn, QStringLiteral("--delete"), old});
                    });
          });
}

// "preselect" is the branch the dialog starts on; it can still be changed there.
void MainWindow::deleteBranch(const QString &preselect)
{
    QStringList candidates = m_localBranches;
    candidates.removeAll(m_branch);
    if (candidates.isEmpty()) {
        QMessageBox::information(this, tr("Delete branch"), tr("There is no other local branch to delete."));
        return;
    }
    const QString repo = m_repo;
    // Which branches have a counterpart on a remote, to offer deleting it there too.
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)%1f%(upstream:short)"),
                      QStringLiteral("refs/heads")},
               [this, repo, candidates, preselect](const GitResult &refs) {
                   if (repo != m_repo)
                       return;
                   QHash<QString, QString> upstream;
                   for (const QString &l : refs.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QStringList f = l.split(QChar(0x1f));
                       if (f.size() == 2 && !f[1].isEmpty())
                           upstream.insert(f[0], f[1]);
                   }
                   QDialog dlg(this);
                   dlg.setWindowTitle(tr("Delete branch"));
                   dlg.setMinimumWidth(380);
                   auto *v = new QVBoxLayout(&dlg);
                   v->addWidget(new QLabel(tr("Branch to delete:")));
                   auto *combo = new QComboBox;
                   combo->addItems(candidates);
                   if (candidates.contains(preselect))
                       combo->setCurrentText(preselect);
                   v->addWidget(combo);
                   auto *onRemote = new QCheckBox;
                   v->addWidget(onRemote);
                   auto sync = [this, combo, onRemote, upstream] {
                       const QString up = upstream.value(combo->currentText());
                       const QString remote = up.section(QLatin1Char('/'), 0, 0);
                       onRemote->setVisible(!up.isEmpty() && m_remotes.contains(remote));
                       onRemote->setText(tr("Also delete %1 on %2").arg(up.section(QLatin1Char('/'), 1), remote));
                       onRemote->setChecked(false);
                   };
                   connect(combo, &QComboBox::currentIndexChanged, &dlg, sync);
                   sync();
                   auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                   buttons->button(QDialogButtonBox::Ok)->setText(tr("Delete"));
                   v->addWidget(buttons);
                   connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                   connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                   if (dlg.exec() != QDialog::Accepted)
                       return;
                   const QString name = combo->currentText();
                   if (name.isEmpty() || optionLike(name))
                       return;
                   const QString up = upstream.value(name);
                   const bool remote = onRemote->isVisibleTo(&dlg) && onRemote->isChecked(); // the dialog is closed by now
                   const QString remoteName_ = up.section(QLatin1Char('/'), 0, 0), remoteBranch = up.section(QLatin1Char('/'), 1);
                   auto deleteRemote = [this, repo, remote, remoteName_, remoteBranch] {
                       if (remote)
                           runOp(tr("Deleting %1 on %2").arg(remoteBranch, remoteName_), repo,
                                 {QStringLiteral("push"), remoteName_, QStringLiteral("--delete"), remoteBranch});
                   };
                   m_git->run(repo, {QStringLiteral("branch"), QStringLiteral("-d"), name},
                              [this, repo, name, deleteRemote](const GitResult &r) {
                                  if (r.ok()) {
                                      deleteRemote();
                                      refresh();
                                      return;
                                  }
                                  if (!r.errorText().contains(QLatin1String("not fully merged"))) {
                                      showError(tr("Delete branch"), r.errorText());
                                      return;
                                  }
                                  if (QMessageBox::warning(this, tr("Delete branch"),
                                                           tr("\"%1\" has commits that are not merged anywhere.\nDelete it anyway?").arg(name),
                                                           QMessageBox::Yes | QMessageBox::No)
                                      == QMessageBox::Yes)
                                      runOp(tr("Deleting %1").arg(name), repo, {QStringLiteral("branch"), QStringLiteral("-D"), name},
                                            deleteRemote);
                              });
               });
}

void MainWindow::mergeBranch(bool squash)
{
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")},
               [this, repo, squash](const GitResult &r) {
                   QStringList refs;
                   for (const QString &x : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QString t = x.trimmed();
                       if (t != m_branch && !t.endsWith(QLatin1String("/HEAD")) && !m_remotes.contains(t))
                           refs << t;
                   }
                   if (refs.isEmpty())
                       return;
                   bool ok = false;
                   const QString into = m_branch.isEmpty() ? tr("HEAD") : m_branch;
                   const QString name = QInputDialog::getItem(this, squash ? tr("Squash and merge") : tr("Merge"),
                                                              squash ? tr("Squash all commits of a branch into %1:").arg(into)
                                                                     : tr("Merge into %1:").arg(into),
                                                              refs, 0, false, &ok);
                   if (!ok || name.isEmpty() || optionLike(name))
                       return;
                   if (!squash) {
                       runOp(tr("Merging %1").arg(name), repo, {QStringLiteral("merge"), QStringLiteral("--no-edit"), name});
                       return;
                   }
                   // The changes are staged but not committed: the user writes the message.
                   runOp(tr("Squashing %1").arg(name), repo, {QStringLiteral("merge"), QStringLiteral("--squash"), name}, [this, repo, name] {
                       if (repo != m_repo)
                           return;
                       m_tabs->setCurrentIndex(0);
                       if (m_summary->text().trimmed().isEmpty())
                           m_summary->setText(tr("Squash merge of %1").arg(name));
                       m_summary->setFocus();
                   });
               });
}

void MainWindow::checkoutRemoteBranch()
{
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/remotes")},
               [this, repo](const GitResult &r) {
                   QStringList refs;
                   for (const QString &x : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QString t = x.trimmed();
                       if (!t.endsWith(QLatin1String("/HEAD")) && !m_remotes.contains(t))
                           refs << t;
                   }
                   if (refs.isEmpty()) {
                       QMessageBox::information(this, tr("Checkout remote branch"), tr("No remote branches. Try Fetch first."));
                       return;
                   }
                   bool ok = false;
                   const QString ref = QInputDialog::getItem(this, tr("Checkout remote branch"), tr("Remote branch:"), refs, 0, false, &ok);
                   if (!ok || ref.isEmpty())
                       return;
                   checkoutRemoteRef(ref);
               });
}

// Switches to the local branch of that name, created from the remote one when there is none.
void MainWindow::checkoutRemoteRef(const QString &ref)
{
    const QString local = ref.mid(remoteOf(ref).size() + 1);
    if (local.isEmpty())
        return;
    if (optionLike(ref) || optionLike(local)) {
        showError(tr("Checkout remote branch"), tr("Refusing to use a branch name that starts with \"-\"."));
        return;
    }
    if (m_localBranches.contains(local))
        switchBranch(local);
    else
        leaveDetachedHead(QStringLiteral("refs/remotes/") + ref, [this, local, ref] {
            switchWithChanges(local, {QStringLiteral("switch"), QStringLiteral("--track"), QStringLiteral("-c"), local, ref});
        });
}

void MainWindow::createTag(const QString &sha)
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Create tag"));
    dlg.setMinimumWidth(420);
    auto *v = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;
    auto *name = new QLineEdit;
    name->setPlaceholderText(QStringLiteral("v1.0.0"));
    auto *message = new QPlainTextEdit;
    message->setPlaceholderText(tr("Optional message (creates an annotated tag)"));
    message->setFixedHeight(80);
    auto *push = new QCheckBox(tr("Push the tag to %1").arg(remoteName()));
    push->setVisible(!m_remotes.isEmpty());
    form->addRow(tr("Tag name"), name);
    form->addRow(tr("Message"), message);
    v->addWidget(new QLabel(tr("On commit %1").arg(sha.left(10))));
    v->addLayout(form);
    v->addWidget(push);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Create tag"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString tag = name->text().trimmed();
    if (tag.isEmpty() || optionLike(tag) || tag.contains(QLatin1Char(' '))) {
        showError(tr("Create tag"), tr("\"%1\" is not a valid tag name.").arg(tag));
        return;
    }
    QStringList args{QStringLiteral("tag")};
    const QString msg = message->toPlainText().trimmed();
    if (!msg.isEmpty())
        args << QStringLiteral("-a") << QStringLiteral("-m") << msg;
    args << QStringLiteral("--") << tag << sha;
    // Not push->isVisible(): the dialog is closed by now, so that is always false and the tag
    // was never pushed even with the box ticked.
    const bool doPush = !m_remotes.isEmpty() && push->isChecked();
    runOp(tr("Creating tag %1").arg(tag), m_repo, args, [this, tag, doPush] {
        if (doPush)
            pushTag(tag);
    });
}

void MainWindow::pushTag(const QString &tag)
{
    if (m_remotes.isEmpty())
        return;
    runOp(tr("Pushing tag %1").arg(tag), m_repo,
          {QStringLiteral("push"), QStringLiteral("--progress"), remoteName(), QStringLiteral("refs/tags/") + tag});
}

void MainWindow::deleteTag(const QString &tag)
{
    // Same layout as the Create tag dialog (a QMessageBox clipped the longer button labels).
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Delete tag"));
    dlg.setMinimumWidth(380);
    auto *v = new QVBoxLayout(&dlg);
    auto *question = new QLabel(tr("Delete tag \"%1\"?").arg(tag));
    question->setTextFormat(Qt::PlainText);
    v->addWidget(question);
    auto *onRemote = new QCheckBox(tr("Also delete it on %1").arg(remoteName()));
    onRemote->setVisible(!m_remotes.isEmpty());
    v->addWidget(onRemote);
    v->addSpacing(4);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Delete"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const bool remote = !m_remotes.isEmpty() && onRemote->isChecked();
    const QString repo = m_repo;
    runOp(tr("Deleting tag %1").arg(tag), repo, {QStringLiteral("tag"), QStringLiteral("-d"), QStringLiteral("--"), tag},
          [this, repo, tag, remote] {
              if (remote)
                  runOp(tr("Deleting tag %1 on %2").arg(tag, remoteName()), repo,
                        {QStringLiteral("push"), remoteName(), QStringLiteral("--delete"), QStringLiteral("refs/tags/") + tag});
          });
}

void MainWindow::stash()
{
    runOp(tr("Stashing changes"), m_repo,
          {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("-m"), QStringLiteral("GitDesk Qt stash")});
}

void MainWindow::stashPop()
{
    runOp(tr("Restoring stash"), m_repo, {QStringLiteral("stash"), QStringLiteral("pop")});
}

// Lists the stashes with their changes; each can be applied, restored (applied and dropped) or dropped.
void MainWindow::showStashes()
{
    if (m_repo.isEmpty())
        return;
    const QString repo = m_repo;
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("stashDialog"));
    dlg.setWindowTitle(tr("Stashes"));
    dlg.resize(900, 560);
    auto *v = new QVBoxLayout(&dlg);
    auto *split = new QSplitter;
    auto *list = new QListWidget;
    list->setObjectName(QStringLiteral("stashList"));
    auto *diff = new DiffView;
    split->addWidget(list);
    split->addWidget(diff);
    split->setStretchFactor(1, 1);
    split->setSizes({260, 640});
    v->addWidget(split, 1);
    auto *buttons = new QDialogButtonBox;
    QPushButton *apply = buttons->addButton(tr("Apply"), QDialogButtonBox::ActionRole);
    QPushButton *pop = buttons->addButton(tr("Restore"), QDialogButtonBox::ActionRole);
    QPushButton *drop = buttons->addButton(tr("Drop…"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    apply->setToolTip(tr("Apply the changes and keep the stash"));
    pop->setToolTip(tr("Apply the changes and remove the stash"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    QPointer<QDialog> guard(&dlg);
    auto reload = [this, repo, list, diff, guard, apply, pop, drop] {
        m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%s%x1f%cr")},
                   [list, diff, guard, apply, pop, drop](const GitResult &r) {
                       if (!guard)
                           return;
                       list->clear();
                       for (const QString &l : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                           const QStringList f = l.split(QChar(0x1f));
                           if (f.size() < 3)
                               continue;
                           auto *it = new QListWidgetItem(f[1] + QStringLiteral("\n") + f[2]);
                           it->setData(Qt::UserRole, f[0]);
                           it->setToolTip(f[0]);
                           list->addItem(it);
                       }
                       const bool any = list->count() > 0;
                       for (QPushButton *b : {apply, pop, drop})
                           b->setEnabled(any);
                       if (any)
                           list->setCurrentRow(0);
                       else
                           diff->setMessage(QObject::tr("No stashes"));
                   });
    };
    connect(list, &QListWidget::currentItemChanged, &dlg, [this, repo, diff, guard](QListWidgetItem *it) {
        if (!it)
            return;
        m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("show"), QStringLiteral("-p"), QStringLiteral("--include-untracked"),
                          QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), it->data(Qt::UserRole).toString()},
                   [diff, guard](const GitResult &r) {
                       if (!guard)
                           return;
                       if (r.ok() && !r.out.isEmpty())
                           diff->setDiff(r.outText());
                       else
                           diff->setMessage(r.ok() ? tr("No changes") : r.errorText());
                   });
    });
    auto current = [list] { return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString(); };
    connect(apply, &QPushButton::clicked, &dlg, [this, repo, current, reload] {
        if (const QString ref = current(); !ref.isEmpty())
            runOp(tr("Applying %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("apply"), ref}, reload);
    });
    connect(pop, &QPushButton::clicked, &dlg, [this, repo, current, reload] {
        if (const QString ref = current(); !ref.isEmpty())
            runOp(tr("Restoring %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("pop"), ref}, reload);
    });
    connect(drop, &QPushButton::clicked, &dlg, [this, repo, current, reload, &dlg] {
        const QString ref = current();
        if (ref.isEmpty()
            || QMessageBox::warning(&dlg, tr("Drop stash"), tr("Drop %1? Its changes will be lost.").arg(ref),
                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                   != QMessageBox::Yes)
            return;
        runOp(tr("Dropping %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("drop"), ref}, reload);
    });
    reload();
    dlg.exec();
}
