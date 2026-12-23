#pragma once

#include "dialogs/CommitBrowser.h"

class CodePane;
class QLabel;
class QPushButton;

// A file with the commit, author and date that last changed each line; the selected line's commit is shown below.
class BlameDialog : public QDialog
{
    Q_OBJECT
public:
    // An empty rev annotates the working copy.
    BlameDialog(GitRunner *git, const QString &repo, const QString &path, const QString &rev,
                const FileWindowActions &actions, QWidget *parent = nullptr);

    const Blame &blame() const { return m_blame; }
    void selectLine(int line);
    void annotateBefore(); // the version before the selected line's commit
    void goBack();

private:
    struct Version
    {
        QString path, rev;
        int line = 0;
    };
    void load(const Version &v);
    void apply(const Blame &b, int line);
    void updateButtons();
    int currentCommit() const;

    GitRunner *m_git;
    QString m_repo;
    FileWindowActions m_actions;
    Version m_version;
    QVector<Version> m_back;
    Blame m_blame;
    QVector<QString> m_dates; // per commit
    QVector<int> m_age;       // per commit: 0 (oldest) … 100 (newest)
    int m_shown = -1;         // commit whose changes are shown
    int m_dateWidth = 0;
    int m_authorWidth = 0;
    quint64 m_token = 0;     // changes shown below
    quint64 m_loadToken = 0; // the annotated file
    CodePane *m_pane;
    DiffView *m_diff;
    QLabel *m_title;
    QLabel *m_commit;
    QPushButton *m_backButton;
    QPushButton *m_beforeButton;
    QPushButton *m_historyButton;
};
