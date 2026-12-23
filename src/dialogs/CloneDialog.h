#pragma once

#include <QDialog>

class QLineEdit;

class CloneDialog : public QDialog
{
    Q_OBJECT
public:
    explicit CloneDialog(const QString &defaultParentDir, QWidget *parent = nullptr);

    QString url() const;
    QString destination() const;

    void accept() override;

private:
    void updateNameFromUrl();

    QLineEdit *m_url = nullptr;
    QLineEdit *m_parentDir = nullptr;
    QLineEdit *m_name = nullptr;
    bool m_nameEdited = false;
};
