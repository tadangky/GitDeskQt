#pragma once

#include <QDialog>
#include <QMap>
#include <QSet>
#include <QStringList>

class GitRunner;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

// Edits `git config` for one scope: --global (the whole machine, ~/.gitconfig) or --local (one repository).
// Common settings get dedicated fields; every other single-valued key is editable in a table.
class GitConfigDialog : public QDialog
{
    Q_OBJECT
public:
    enum class Scope { Global, Local };

    GitConfigDialog(GitRunner *git, Scope scope, const QString &repo, QWidget *parent = nullptr);

    void accept() override;

private:
    struct Choice
    {
        QString key;
        QComboBox *combo;
    };

    void load();
    void populate();
    void setBusy(bool busy, const QString &text = {});
    void runNext();
    void addRow(const QString &key, const QString &value, bool editable);
    QString scopeFlag() const;
    QString inheritedHint(const QString &key) const;
    QComboBox *makeChoice(const QString &key, const QStringList &values);

    GitRunner *m_git;
    Scope m_scope;
    QString m_workDir;

    QMap<QString, QString> m_orig;      // single-valued keys in this scope
    QSet<QString> m_readOnly;           // multi-valued / value-less keys: shown, not edited here
    QMap<QString, QString> m_inherited; // effective values from other scopes (Local only)
    QString m_origin;
    QList<QStringList> m_pending;
    int m_loads = 0;

    QLabel *m_fileLabel = nullptr;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_email = nullptr;
    QLineEdit *m_defaultBranch = nullptr;
    QList<Choice> m_choices;
    QTableWidget *m_table = nullptr;
    QPushButton *m_addBtn = nullptr;
    QPushButton *m_removeBtn = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
    QLabel *m_status = nullptr;
};
