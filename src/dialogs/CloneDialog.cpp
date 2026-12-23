#include "dialogs/CloneDialog.h"

#include "hosting/HostingDialogs.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>

CloneDialog::CloneDialog(const QString &defaultParentDir, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Clone a repository"));
    setMinimumWidth(520);

    m_url = new QLineEdit(this);
    m_url->setPlaceholderText(QStringLiteral("https://example.com/user/project.git"));
    m_parentDir = new QLineEdit(QDir::toNativeSeparators(defaultParentDir), this);
    m_name = new QLineEdit(this);

    auto *browse = new QPushButton(tr("Browse…"), this);
    auto *dirRow = new QHBoxLayout;
    dirRow->addWidget(m_parentDir, 1);
    dirRow->addWidget(browse);

    auto *pick = new QPushButton(tr("Your repositories…"), this);
    pick->setToolTip(tr("Choose from the repositories of a connected GitHub / GitLab account"));
    auto *urlRow = new QHBoxLayout;
    urlRow->addWidget(m_url, 1);
    urlRow->addWidget(pick);
    connect(pick, &QPushButton::clicked, this, [this] {
        RepoPickerDialog dlg(this);
        if (dlg.exec() == QDialog::Accepted && !dlg.cloneUrl().isEmpty())
            m_url->setText(dlg.cloneUrl());
    });

    auto *form = new QFormLayout;
    form->addRow(tr("Repository URL"), urlRow);
    form->addRow(tr("Parent folder"), dirRow);
    form->addRow(tr("Folder name"), m_name);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Clone"));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);

    connect(m_url, &QLineEdit::textChanged, this, &CloneDialog::updateNameFromUrl);
    connect(m_name, &QLineEdit::textEdited, this, [this] { m_nameEdited = true; });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Choose parent folder"), m_parentDir->text());
        if (!d.isEmpty())
            m_parentDir->setText(QDir::toNativeSeparators(d));
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &CloneDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &CloneDialog::reject);
}

void CloneDialog::updateNameFromUrl()
{
    if (m_nameEdited)
        return;
    QString u = m_url->text().trimmed();
    while (u.endsWith(QLatin1Char('/')))
        u.chop(1);
    QString name = u.section(QRegularExpression(QStringLiteral("[/:\\\\]")), -1);
    if (name.endsWith(QLatin1String(".git")))
        name.chop(4);
    m_name->setText(name);
}

QString CloneDialog::url() const
{
    return m_url->text().trimmed();
}

QString CloneDialog::destination() const
{
    return QDir(QDir::fromNativeSeparators(m_parentDir->text().trimmed())).filePath(m_name->text().trimmed());
}

void CloneDialog::accept()
{
    if (url().isEmpty() || m_name->text().trimmed().isEmpty() || m_parentDir->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Please fill in the URL, parent folder and folder name."));
        return;
    }
    const QDir dest(destination());
    if (dest.exists() && !dest.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("The destination folder already exists and is not empty."));
        return;
    }
    QDir().mkpath(QDir::fromNativeSeparators(m_parentDir->text().trimmed()));
    QDialog::accept();
}
