#include "transfer_dialog.h"
#include "app/transfer_qr.h"
#include "library/transfer_server.h"
#include "support/strings.h"
#include "ui/controls/labels/interface_label.h"
#include "ui/dialogs/modal_action.h"
#include "ui/style/look.h"
#include "ui/style/fonts.h"
#include "ui/style/metrics.h"
#include <QHideEvent>
#include <QPixmap>

namespace kobalt::library {
namespace {
QString summary(const TransferStatus &state)
{
    const auto size = state.bytes < 100000 ? QStringLiteral("<0.1")
                                           : QString::number(state.bytes / 1000000.0, 'f', 1);
    return state.received == 1 ? strings::get("transfer.one").arg(size)
                               : strings::get("transfer.many").arg(state.received).arg(size);
}
} // namespace

TransferDialog::TransferDialog(QWidget *parent, bool privateShelf) : ModalOverlay(parent)
{
    setObjectName("transferBooks");
    setDimmed(true);
    setStandardModal(true);
    instructions =
            card()->heading(strings::get("transfer.title"), strings::get("transfer.starting"),
                            "modalTitle", "modalDescription")
                    .description;
    connection = new QWidget(card());
    auto *column = new QVBoxLayout(connection);
    const int inset = ui::metrics::chrome::inset;
    column->setContentsMargins(inset, 0, inset, ui::metrics::notice::cardMargins.bottom());
    column->setSpacing(ui::metrics::notice::headingGap);
    qr = new QLabel(connection);
    qr->setObjectName("transferQr");
    qr->setAlignment(Qt::AlignCenter);
    column->addWidget(qr);
    const auto line = [this, column](const char *name, bool bold) {
        auto *label = new ui::InterfaceLabel(connection);
        label->setObjectName(name);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignCenter);
        ui::setTreeLook(label, ui::looks::font(ui::metrics::notice::descriptionText, bold));
        column->addWidget(label);
        return label;
    };
    address = line("transferAddress", true);
    code = line("transferCode", true);
    auto pinFont = ui::captionFont(ui::metrics::notice::titleText);
    pinFont.setBold(true);
    code->setFont(pinFont);
    ui::setTreeLook(
            code, ui::looks::font(ui::metrics::notice::titleText, true).typeface(ui::Face::Chrome));
    line("transferDestination", false)
            ->setText(privateShelf ? strings::get("transfer.private")
                                   : strings::get("transfer.public"));
    column->addSpacing(ui::metrics::notice::headingGap);
    status = line("transferStatus", false);
    card()->rows()->addWidget(connection);
    connection->hide();
    finish = ui::makeModalButton(card(), { strings::get("common.done"), "transferDone" }, true);
    card()->adaptiveActions({ finish });
    connect(finish, &QPushButton::clicked, this, [this] {
        if (done) {
            finish->setEnabled(false);
            const auto action = done;
            action();
        }
    });
}

void TransferDialog::updateStatus(const TransferStatus &state, bool wifiLost)
{
    if (state.stopped || state.failed || state.expired || wifiLost) {
        auto text = wifiLost    ? strings::get("transfer.lost")
                : state.expired ? strings::get("transfer.expired")
                : state.failed  ? strings::get("transfer.failed")
                                : QString();
        if (state.received)
            text = (text + '\n' + summary(state)).trimmed();
        message(text);
        return;
    }
    if (state.url.isEmpty())
        return;
    if (connection->isHidden()) {
        instructions->setText(strings::get("transfer.instructions"));
        address->setText(state.url);
        code->setText(strings::get("transfer.code").arg(state.code));
        modules = transferQr(state.qrUrl);
        qr->setVisible(!modules.isNull());
        connection->show();
    }
    const bool receiving = !state.receiving.isEmpty();
    finish->setText(receiving ? strings::get("transfer.stop") : strings::get("common.done"));
    status->setText(receiving                ? strings::get("transfer.receiving")
                            : state.received ? summary(state)
                                             : strings::get("transfer.waiting"));
    fitConnection();
}

void TransferDialog::fitConnection()
{
    fitCard();
    if (modules.isNull())
        return;
    // Measure the labels at the new width before sizing the code. Keep the
    // quiet zone white and use whole pixels per module after rotation too.
    const int available = height() - card()->height() + qr->sizeHint().height() - ui::px(32);
    const int limit = qMin(available, qMin(ui::px(400), width() / 2));
    const int side = modules.width() * qMax(1, limit / modules.width());
    if (qr->sizeHint().width() != side) {
        qr->setPixmap(QPixmap::fromImage(modules.scaled(side, side)));
        fitCard();
    }
}

void TransferDialog::resizeEvent(QResizeEvent *event)
{
    if (modules.isNull())
        ModalOverlay::resizeEvent(event);
    else
        fitConnection();
}

void TransferDialog::message(const QString &text, bool closing)
{
    connection->hide();
    modules = QImage();
    qr->clear();
    code->clear();
    address->clear();
    instructions->setText(text);
    finish->setText(strings::get("common.done"));
    finish->setEnabled(!closing);
    fitCard();
}

void TransferDialog::connecting()
{
    message(strings::get("kosync.connecting"));
    finish->setText(strings::get("common.cancel"));
}

void TransferDialog::connectionFailed()
{
    message(strings::get("transfer.no_address"));
}

void TransferDialog::importing()
{
    message(strings::get("transfer.importing"), true);
}

void TransferDialog::importFailed()
{
    message(strings::get("transfer.import_failed"));
}

void TransferDialog::hideEvent(QHideEvent *event)
{
    ModalOverlay::hideEvent(event);
    const auto stop = hidden;
    if (stop)
        stop();
}
} // namespace kobalt::library
