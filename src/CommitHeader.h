#pragma once

#include <QFrame>
#include <QStringList>

class QLabel;
class QToolButton;

struct CommitDetails
{
    QString sha;
    QString author, authorEmail, authorDate;
    QString committer, committerEmail, committerDate;
    QStringList parents;
    QStringList refs; // %D decorations
    QString subject;
    QString body;

    // Parses `git show -s --format=%H%x1f%an%x1f%ae%x1f%aI%x1f%cn%x1f%ce%x1f%cI%x1f%P%x1f%D%x1f%B`.
    static CommitDetails parse(const QByteArray &raw);
    static QStringList formatArgs();
};

// Readable summary of one commit above the diff in the History tab:
// subject, wrapped message body, author with avatar, dates, SHA, parents and refs.
class CommitHeader : public QFrame
{
    Q_OBJECT
public:
    explicit CommitHeader(QWidget *parent = nullptr);
    void setCommit(const CommitDetails &d);
    void updateTimes(); // "5 min ago" moves on while the commit stays shown
    QString sha() const { return m_details.sha; }

signals:
    void parentClicked(const QString &sha);

protected:
    void changeEvent(QEvent *e) override;

private:
    void render();
    QString metaText() const;

    CommitDetails m_details;
    QWidget *m_avatar = nullptr;
    QLabel *m_subject = nullptr;
    QLabel *m_body = nullptr;
    QToolButton *m_more = nullptr; // long messages are folded
    bool m_expanded = false;
    QLabel *m_meta = nullptr;
    QLabel *m_sha = nullptr;
    QToolButton *m_copy = nullptr;
    QLabel *m_parents = nullptr;
    QLabel *m_refs = nullptr;
};
