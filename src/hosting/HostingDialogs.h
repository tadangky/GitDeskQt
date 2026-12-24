#pragma once

#include "hosting/Hosting.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// Lists signed-in GitHub / GitLab accounts; add (token) or remove them.
class AccountsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AccountsDialog(QWidget *parent = nullptr);

private:
    void reload();
    QListWidget *m_list = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_remove = nullptr;
    bool m_searching = false;
};

class AddAccountDialog : public QDialog
{
    Q_OBJECT
public:
    AddAccountDialog(Account::Kind kind, QWidget *parent = nullptr);
    void accept() override;

private:
    void setBusy(bool busy, const QString &text);
    Account::Kind m_kind;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_token = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_ok = nullptr;
};

// Picks one of the user's repositories on a connected account (for cloning).
class RepoPickerDialog : public QDialog
{
    Q_OBJECT
public:
    explicit RepoPickerDialog(QWidget *parent = nullptr);
    QString cloneUrl() const { return m_cloneUrl; }
    void accept() override;

private:
    void loadAccount();
    void applyFilter();
    QComboBox *m_account = nullptr;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QLabel *m_status = nullptr;
    QString m_cloneUrl;
    int m_loadToken = 0;
};

// Creates a repository on a connected account; the caller then adds it as a remote and pushes.
class PublishDialog : public QDialog
{
    Q_OBJECT
public:
    PublishDialog(const QString &defaultName, QWidget *parent = nullptr);
    HostedRepo created() const { return m_created; }
    void accept() override;

private:
    QComboBox *m_account = nullptr;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_description = nullptr;
    QCheckBox *m_private = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_ok = nullptr;
    HostedRepo m_created;
};
