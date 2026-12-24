#include "hosting/HostingDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

namespace {

void fillAccounts(QComboBox *combo)
{
    combo->clear();
    for (const Account &a : AccountStore::instance().accounts())
        combo->addItem(QStringLiteral("%1 — %2").arg(a.kindName(), a.displayName()), a.id());
}

const Account *accountById(const QString &id)
{
    static Account found;
    for (const Account &a : AccountStore::instance().accounts())
        if (a.id() == id) {
            found = a;
            return &found;
        }
    return nullptr;
}

QLabel *statusLabel()
{
    auto *l = new QLabel;
    l->setObjectName(QStringLiteral("sectionLabel"));
    l->setWordWrap(true);
    l->setTextFormat(Qt::PlainText);
    return l;
}

} // namespace

// ───────────────────────────── AccountsDialog ─────────────────────────────

AccountsDialog::AccountsDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Accounts"));
    resize(480, 340);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Sign-ins that git has already saved (for example with Git Credential Manager) "
                                "are used automatically. You can also connect GitHub or GitLab, including "
                                "self-hosted servers, with a personal access token; it is kept in the system "
                                "credential store and used for clone, fetch, pull and push over HTTPS."));
    intro->setWordWrap(true);
    v->addWidget(intro);
    m_list = new QListWidget;
    v->addWidget(m_list, 1);
    m_status = statusLabel();
    m_status->hide();
    v->addWidget(m_status);

    auto *row = new QHBoxLayout;
    auto *addGh = new QPushButton(tr("Add GitHub account…"));
    auto *addGl = new QPushButton(tr("Add GitLab account…"));
    m_remove = new QPushButton(tr("Remove"));
    row->addWidget(addGh);
    row->addWidget(addGl);
    row->addStretch(1);
    row->addWidget(m_remove);
    v->addLayout(row);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    v->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(addGh, &QPushButton::clicked, this, [this] { AddAccountDialog(Account::GitHub, this).exec(); });
    connect(addGl, &QPushButton::clicked, this, [this] { AddAccountDialog(Account::GitLab, this).exec(); });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        QListWidgetItem *it = m_list->currentItem();
        if (!it)
            return;
        const Account *a = accountById(it->data(Qt::UserRole).toString());
        if (!a)
            return;
        const Account account = *a;
        const QString question = account.fromGit
                                     ? tr("Remove %1 from this app?\n\nThe sign-in saved by git is kept, and git still uses it.")
                                           .arg(account.displayName())
                                     : tr("Remove %1 and delete its token from this computer?\n\n"
                                          "To revoke the token itself, delete it in your %2 settings.")
                                           .arg(account.displayName(), account.kindName());
        if (QMessageBox::question(this, tr("Remove account"), question) == QMessageBox::Yes)
            AccountStore::instance().remove(account);
    });
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) { m_remove->setEnabled(row >= 0); });
    connect(&AccountStore::instance(), &AccountStore::changed, this, &AccountsDialog::reload);
    m_searching = true;
    reload();
    QPointer<AccountsDialog> self(this);
    AccountStore::instance().discover([self](const QString &problems) {
        if (!self)
            return;
        self->m_searching = false;
        self->m_status->setText(problems);
        self->m_status->setVisible(!problems.isEmpty());
        if (AccountStore::instance().accounts().isEmpty())
            self->reload();
    });
}

void AccountsDialog::reload()
{
    m_list->clear();
    for (const Account &a : AccountStore::instance().accounts()) {
        auto *it = new QListWidgetItem(QStringLiteral("%1   %2%3%4")
                                           .arg(a.kindName(), a.displayName(),
                                                a.name.isEmpty() ? QString() : QStringLiteral("  (%1)").arg(a.name),
                                                a.fromGit ? QStringLiteral("  · ") + tr("saved by git") : QString()));
        it->setData(Qt::UserRole, a.id());
        m_list->addItem(it);
    }
    if (m_list->count() == 0) {
        auto *it = new QListWidgetItem(m_searching ? tr("Looking for sign-ins saved by git…") : tr("No accounts yet"));
        it->setFlags(Qt::NoItemFlags);
        m_list->addItem(it);
    }
    m_remove->setEnabled(false);
}

// ───────────────────────────── AddAccountDialog ─────────────────────────────

AddAccountDialog::AddAccountDialog(Account::Kind kind, QWidget *parent)
    : QDialog(parent)
    , m_kind(kind)
{
    const QString kindName = kind == Account::GitHub ? QStringLiteral("GitHub") : QStringLiteral("GitLab");
    setWindowTitle(tr("Add %1 account").arg(kindName));
    setMinimumWidth(500);
    auto *v = new QVBoxLayout(this);

    m_host = new QLineEdit(kind == Account::GitHub ? QStringLiteral("github.com") : QStringLiteral("gitlab.com"));
    m_token = new QLineEdit;
    m_token->setEchoMode(QLineEdit::Password);
    m_token->setPlaceholderText(kind == Account::GitHub ? QStringLiteral("ghp_… / github_pat_…") : QStringLiteral("glpat-…"));
    auto *form = new QFormLayout;
    form->addRow(tr("Server"), m_host);
    form->addRow(tr("Personal access token"), m_token);
    v->addLayout(form);

    auto *help = new QLabel(kind == Account::GitHub
                                ? tr("Needed scopes: <b>repo</b> (and <b>workflow</b> to push workflow files). "
                                     "<a href=\"#\">Create a token…</a>")
                                : tr("Needed scopes: <b>api</b>, <b>read_user</b>, <b>write_repository</b>. "
                                     "<a href=\"#\">Create a token…</a>"));
    help->setText(help->text() + QStringLiteral("<br>")
                  + tr("Leave the token empty to use the sign-in git has saved for this server."));
    help->setTextFormat(Qt::RichText);
    help->setWordWrap(true);
    connect(help, &QLabel::linkActivated, this, [this] {
        const QString host = m_host->text().trimmed();
        if (!host.isEmpty())
            QDesktopServices::openUrl(QUrl(Hosting::tokenPageUrl(m_kind, host)));
    });
    v->addWidget(help);

    m_status = statusLabel();
    v->addWidget(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Connect"));
    m_ok->setObjectName(QStringLiteral("primary"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &AddAccountDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void AddAccountDialog::setBusy(bool busy, const QString &text)
{
    m_status->setText(text);
    m_ok->setEnabled(!busy);
    m_host->setEnabled(!busy);
    m_token->setEnabled(!busy);
}

void AddAccountDialog::accept()
{
    QString host = m_host->text().trimmed().toLower();
    host.remove(QRegularExpression(QStringLiteral("^https?://")));
    while (host.endsWith(QLatin1Char('/')))
        host.chop(1);
    // A bare host name (optionally with port): the token must never be sent anywhere else.
    static const QRegularExpression hostRe(QStringLiteral("^[a-z0-9]([a-z0-9-]*[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)*$"));
    if (!hostRe.match(host).hasMatch()) {
        m_status->setText(tr("Enter a server name such as github.com or gitlab.example.com."));
        return;
    }
    const QString token = m_token->text().trimmed();
    QPointer<AddAccountDialog> self(this);
    if (token.isEmpty()) {
        setBusy(true, tr("Checking the sign-in saved by git…"));
        AccountStore::instance().addFromGit(m_kind, host, [self](const QString &err) {
            if (!self)
                return;
            if (!err.isEmpty())
                self->setBusy(false, err);
            else
                self->QDialog::accept();
        });
        return;
    }
    setBusy(true, tr("Checking the token…"));
    HostingApi::instance().verify(m_kind, host, token, [self, token](const Account &a, const QString &err) {
        if (!self)
            return;
        if (!err.isEmpty()) {
            self->setBusy(false, err);
            return;
        }
        AccountStore::instance().add(a, token, [self](const QString &saveErr) {
            if (!self)
                return;
            if (!saveErr.isEmpty())
                self->setBusy(false, saveErr);
            else
                self->QDialog::accept();
        });
    });
}

// ───────────────────────────── RepoPickerDialog ─────────────────────────────

RepoPickerDialog::RepoPickerDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Your repositories"));
    resize(560, 520);
    auto *v = new QVBoxLayout(this);
    m_account = new QComboBox;
    fillAccounts(m_account);
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    m_list = new QListWidget;
    m_status = statusLabel();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Choose"));
    v->addWidget(m_account);
    v->addWidget(m_filter);
    v->addWidget(m_list, 1);
    v->addWidget(m_status);
    v->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &RepoPickerDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_account, &QComboBox::currentIndexChanged, this, &RepoPickerDialog::loadAccount);
    connect(m_filter, &QLineEdit::textChanged, this, &RepoPickerDialog::applyFilter);
    connect(m_list, &QListWidget::itemDoubleClicked, this, &RepoPickerDialog::accept);

    if (m_account->count() > 0) {
        loadAccount();
        return;
    }
    m_status->setText(tr("Looking for sign-ins saved by git…"));
    QPointer<RepoPickerDialog> self(this);
    AccountStore::instance().discover([self](const QString &problems) {
        if (!self)
            return;
        fillAccounts(self->m_account); // selecting the first one loads its repositories
        if (self->m_account->count() == 0)
            self->m_status->setText(problems.isEmpty() ? tr("No accounts connected. Use File → Accounts… first.") : problems);
    });
}

void RepoPickerDialog::loadAccount()
{
    m_list->clear();
    const Account *a = accountById(m_account->currentData().toString());
    if (!a)
        return;
    m_status->setText(tr("Loading…"));
    const int token = ++m_loadToken;
    QPointer<RepoPickerDialog> self(this);
    HostingApi::instance().listRepos(*a, [self, token](const QList<HostedRepo> &repos, const QString &err) {
        if (!self || token != self->m_loadToken)
            return;
        for (const HostedRepo &r : repos) {
            auto *it = new QListWidgetItem(r.isPrivate ? QStringLiteral("%1  🔒").arg(r.fullName) : r.fullName);
            it->setData(Qt::UserRole, r.cloneUrl);
            it->setToolTip(r.description);
            self->m_list->addItem(it);
        }
        self->m_status->setText(!err.isEmpty() ? err : tr("%n repositories", nullptr, int(repos.size())));
        self->applyFilter();
    });
}

void RepoPickerDialog::applyFilter()
{
    const QString f = m_filter->text().trimmed();
    for (int i = 0; i < m_list->count(); ++i)
        m_list->item(i)->setHidden(!f.isEmpty() && !m_list->item(i)->text().contains(f, Qt::CaseInsensitive));
}

void RepoPickerDialog::accept()
{
    QListWidgetItem *it = m_list->currentItem();
    if (!it || it->isHidden())
        return;
    m_cloneUrl = it->data(Qt::UserRole).toString();
    QDialog::accept();
}

// ───────────────────────────── PublishDialog ─────────────────────────────

PublishDialog::PublishDialog(const QString &defaultName, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Publish repository"));
    setMinimumWidth(460);
    auto *v = new QVBoxLayout(this);
    m_account = new QComboBox;
    fillAccounts(m_account);
    m_name = new QLineEdit(defaultName);
    m_description = new QLineEdit;
    m_private = new QCheckBox(tr("Keep this repository private"));
    m_private->setChecked(true);
    auto *form = new QFormLayout;
    form->addRow(tr("Account"), m_account);
    form->addRow(tr("Name"), m_name);
    form->addRow(tr("Description"), m_description);
    form->addRow(QString(), m_private);
    v->addLayout(form);
    m_status = statusLabel();
    v->addWidget(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Publish"));
    m_ok->setObjectName(QStringLiteral("primary"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &PublishDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void PublishDialog::accept()
{
    const Account *a = accountById(m_account->currentData().toString());
    const QString name = m_name->text().trimmed();
    if (!a || name.isEmpty()) {
        m_status->setText(!a ? tr("Connect an account first (File → Accounts…).") : tr("Enter a name."));
        return;
    }
    m_ok->setEnabled(false);
    m_status->setText(tr("Creating %1 on %2…").arg(name, a->host));
    QPointer<PublishDialog> self(this);
    HostingApi::instance().createRepo(*a, name, m_description->text().trimmed(), m_private->isChecked(),
                                      [self](const HostedRepo &r, const QString &err) {
                                          if (!self)
                                              return;
                                          if (!err.isEmpty()) {
                                              self->m_ok->setEnabled(true);
                                              self->m_status->setText(err);
                                              return;
                                          }
                                          self->m_created = r;
                                          self->QDialog::accept();
                                      });
}
