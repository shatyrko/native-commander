#include "conversion.h"

#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QLocale>
#include <QPainter>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {

/// What takes longer than this gets a window.
constexpr int slowReading = 500;
/// A document in an archive has to be unpacked first.
constexpr quint64 mostUnpacked = quint64(512) * 1024 * 1024;
/// More of them would not fit into the window.
constexpr qsizetype mostLanguages = 8;
/// A longer text is not for the clipboard, and hardly a note.
constexpr qint64 mostText = 16 * 1024 * 1024;

/// The name of a file without its extension.
QString stemOf(const QByteArray &path) {
    const QString name = readable(nameOf(path));
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? name.first(dot) : name;
}

Documents::Result convert(const QByteArray &path, const Documents::Wish &wish,
                          const QByteArray &folder) {
    Documents::Result result;
    QByteArray file = path;
    if (Archives::isInside(path)) {
        const Archives::Taken taken = Archives::takeOut(path, mostUnpacked, wish.goOn);
        if (taken.code != NC_OK) {
            result.code = taken.code;
            result.problem = taken.problem;
            return result;
        }
        file = taken.file;
    }
    if (Documents::readingOf(path) == Documents::Reading::Unknown)
        return Documents::readPlain(file, mostText, folder, stemOf(path));
    return folder.isEmpty() ? Documents::read(file, wish)
                            : Documents::convert(file, wish, folder, stemOf(path));
}

} // namespace

// ---- How far it is ----

class ReadingDialog::Bar : public QWidget {
public:
    Bar() { setFixedHeight(px(8)); }
    double share = 0;

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.12));
        const double round = height() / 2.0;
        painter.drawRoundedRect(rect(), round, round);
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(QRectF(0, 0, qMax<double>(height(), width() * share), height()),
                                round, round);
    }
};

ReadingDialog::ReadingDialog(QWidget *window)
    : Dialog(window, tr("Reading the Text"), 460),
      m_text(new Label({}, 14, Weight::Normal, Ink::Second)), m_bar(new Bar) {
    m_text->setWordWrap(true);
    body()->addWidget(m_text);
    body()->addWidget(m_bar);
    addButton(tr("Stop"), Button::Kind::Usual, [this] {
        emit stopped();
        done();
    });
    Button *leave = addButton(tr("Go On in Background"), Button::Kind::Main, [this] { done(); });
    open(leave);
}

void ReadingDialog::setState(const QString &file, int number, int count, size_t done, size_t of) {
    QString text = u"“%1”"_s.arg(file);
    if (count > 1)
        text += tr(", file %1 of %2").arg(number).arg(count);
    if (of > 1)
        text += tr(", page %1 of %2").arg(qMin(done + 1, of)).arg(of);
    m_text->setText(text);
    const double inFile = of > 0 ? static_cast<double>(done) / static_cast<double>(of) : 0;
    m_bar->share = (number - 1 + inFile) / qMax(1, count);
    m_bar->update();
}

// ---- The languages ----

QString nameOfLanguage(const QString &code) {
    // Some have a part for the script: chi_sim, aze_cyrl.
    const QString own = code.section(u'_', 0, 0);
    const QLocale::Language language = QLocale::codeToLanguage(own, QLocale::AnyLanguageCode);
    if (language == QLocale::AnyLanguage || language == QLocale::C)
        return code;
    const QString name = QLocale::languageToString(language);
    const QString script = code.section(u'_', 1);
    return script.isEmpty() ? name : u"%1 (%2)"_s.arg(name, script);
}

LanguagesDialog::LanguagesDialog(QWidget *window, const QStringList &languages,
                                 const QString &before)
    : Dialog(window, tr("In Which Languages Is It?"), 460) {
    auto *text = new Label(tr("The pages are pictures, so the letters have to be recognized. With "
                              "fewer languages this is faster and makes fewer mistakes."),
                           14, Weight::Normal, Ink::Second);
    text->setWordWrap(true);
    body()->addWidget(text);
    QStringList chosenOnes = before.split(u'+', Qt::SkipEmptyParts);
    chosenOnes.removeIf([&](const QString &one) { return !languages.contains(one); });
    if (chosenOnes.isEmpty()) {
        // The languages of the person, as far as they are installed.
        for (const QString &one : languages)
            for (const QString &mine : QLocale::system().uiLanguages())
                if (QLocale::codeToLanguage(one.section(u'_', 0, 0), QLocale::AnyLanguageCode) ==
                        QLocale(mine).language() &&
                    !chosenOnes.contains(one))
                    chosenOnes << one;
        if (chosenOnes.isEmpty())
            chosenOnes << (languages.contains("eng"_L1) ? u"eng"_s : languages.constFirst());
    }
    std::function<QString()> answer;
    QWidget *first = nullptr;
    if (languages.size() <= mostLanguages) {
        QList<std::pair<QString, Switch *>> switches;
        for (const QString &one : languages) {
            auto *own = new Switch(nameOfLanguage(one), chosenOnes.contains(one));
            body()->addWidget(own);
            switches.append({one, own});
        }
        first = switches.constFirst().second;
        answer = [switches] {
            QStringList on;
            for (const auto &[code, own] : switches)
                if (own->isOn())
                    on << code;
            return on.join(u'+');
        };
    } else {
        auto *field = new TextField(chosenOnes.join(u'+'));
        body()->addWidget(field);
        auto *all = new Label(tr("Installed: %1").arg(languages.join(", "_L1)), 12, Weight::Normal,
                              Ink::Second);
        all->setWordWrap(true);
        body()->addWidget(all);
        first = field;
        answer = [field, languages] {
            QStringList on = field->text().split(u'+', Qt::SkipEmptyParts);
            for (QString &one : on)
                one = one.trimmed();
            on.removeIf([&](const QString &one) { return !languages.contains(one); });
            return on.join(u'+');
        };
    }
    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    Button *go = addButton(tr("Read the Text"), Button::Kind::Main, [this, answer] {
        const QString wanted = answer();
        if (wanted.isEmpty())
            return;
        done();
        emit chosen(wanted);
    });
    open(languages.size() <= mostLanguages ? go : first);
}

// ---- The work ----

Conversion::Conversion(QWidget *window, Settings &settings, QList<QByteArray> files,
                       const QByteArray &folder)
    : QObject(window), m_window(window), m_settings(settings), m_folder(folder) {
    m_slow.setSingleShot(true);
    m_slow.setInterval(slowReading);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        m_dialog = new ReadingDialog(m_window);
        connect(m_dialog, &ReadingDialog::stopped, this, [this] {
            *m_goOn = false;
            // What is written already stays, and is told about.
            m_scans.clear();
        });
        if (m_state)
            m_state();
    });
    // Whoever made this has to be able to connect to it before anything happens.
    QMetaObject::invokeMethod(
        this, [this, files = std::move(files)] { begin(files, std::nullopt); },
        Qt::QueuedConnection);
}

Conversion::~Conversion() {
    if (m_goOn)
        *m_goOn = false;
}

void Conversion::begin(const QList<QByteArray> &files, const std::optional<QString> &languages) {
    m_goOn = std::make_shared<std::atomic<bool>>(true);
    m_left = files.size();
    m_isRecognizing = languages.has_value();
    m_slow.start();
    const auto count = static_cast<int>(files.size());
    const QPointer<Conversion> self(this);
    QThreadPool::globalInstance()->start(
        [self, files, languages, count, folder = m_folder, goOn = m_goOn, application = qApp] {
            // Everything that touches the window happens on its thread.
            const auto tell = [&](std::function<void()> what) {
                QMetaObject::invokeMethod(
                    application,
                    [self, goOn, what = std::move(what)] {
                        if (self)
                            what();
                    },
                    Qt::QueuedConnection);
            };
            int number = 0;
            for (const QByteArray &file : files) {
                ++number;
                const auto show = [&, file, number](size_t done, size_t of) {
                    tell([self, file, number, count, done, of] {
                        self->m_state = [self, file, number, count, done, of] {
                            if (self->m_dialog)
                                self->m_dialog->setState(readable(nameOf(file)), number, count,
                                                         done, of);
                        };
                        self->m_state();
                    });
                };
                show(0, 0);
                Documents::Wish wish;
                wish.whole = true;
                wish.languages = languages;
                wish.goOn = goOn;
                size_t before = 0;
                wish.progress = [&](size_t done, size_t of) {
                    if (std::exchange(before, done + 1) != done + 1)
                        show(done, of);
                };
                Outcome outcome{file, {}};
                if (goOn->load())
                    outcome.result = convert(file, wish, folder);
                else
                    outcome.result.code = NC_ERROR_STOPPED;
                tell([self, outcome] { self->take(outcome); });
            }
        });
}

void Conversion::take(const Outcome &outcome) {
    if (outcome.result.code == NC_OK)
        m_done.append(outcome);
    else if (outcome.result.code == NC_ERROR_NO_TEXT && !m_isRecognizing)
        m_scans.append(outcome.file);
    else if (outcome.result.code != NC_ERROR_STOPPED)
        m_failed.append(outcome);
    if (--m_left > 0)
        return;
    m_slow.stop();
    if (m_dialog)
        m_dialog->done();
    if (m_scans.isEmpty() || !m_goOn->load())
        end();
    else
        askForLanguages();
}

void Conversion::askForLanguages() {
    const QPointer<Conversion> self(this);
    QThreadPool::globalInstance()->start([self, application = qApp] {
        const QStringList languages = Documents::languages();
        QMetaObject::invokeMethod(
            application,
            [self, languages] {
                if (!self)
                    return;
                const QList<QByteArray> scans = std::exchange(self->m_scans, {});
                if (languages.isEmpty()) {
                    Documents::Result missing;
                    missing.code = NC_ERROR_MISSING;
                    missing.problem = u"tesseract"_s;
                    for (const QByteArray &scan : scans)
                        self->m_failed.append({scan, missing});
                    self->end();
                    return;
                }
                if (languages.size() == 1) {
                    self->begin(scans, languages.constFirst());
                    return;
                }
                auto *dialog = new LanguagesDialog(self->m_window, languages,
                                                   self->m_settings.recognizedLanguages);
                auto isChosen = std::make_shared<bool>(false);
                connect(dialog, &LanguagesDialog::chosen, self,
                        [self, scans, isChosen](const QString &chosen) {
                            *isChosen = true;
                            self->m_settings.recognizedLanguages = chosen;
                            emit self->settingsChanged();
                            self->begin(scans, chosen);
                        });
                connect(dialog, &Dialog::closed, self, [self, isChosen] {
                    // The answer comes right after the window has closed.
                    QTimer::singleShot(0, self, [self, isChosen] {
                        if (!*isChosen)
                            self->end();
                    });
                });
            },
            Qt::QueuedConnection);
    });
}

void Conversion::end() {
    if (!m_failed.isEmpty()) {
        const Outcome &first = m_failed.constFirst();
        const QString name = readable(nameOf(first.file));
        // Usually all of them have the same reason.
        const bool sameReason =
            std::all_of(m_failed.cbegin(), m_failed.cend(),
                        [&](const Outcome &one) { return one.result.code == first.result.code; });
        QString text = Documents::problemText(first.result);
        if (!sameReason) {
            QStringList lines;
            constexpr qsizetype most = 6;
            for (const Outcome &one : m_failed.first(qMin(m_failed.size(), most)))
                lines << u"“%1”: %2"_s.arg(readable(nameOf(one.file)),
                                           Documents::problemText(one.result));
            if (m_failed.size() > most)
                lines << tr("and %1 more").arg(m_failed.size() - most);
            text = lines.join(u'\n');
        }
        showProblem(m_window,
                    m_failed.size() == 1 ? tr("“%1” could not be read").arg(name)
                                         : tr("%1 files could not be read").arg(m_failed.size()),
                    text);
    }
    emit finished(m_done);
    deleteLater();
}
