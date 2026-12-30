#pragma once

#include "dialog.h"
#include "documents.h"
#include "store.h"

#include <QPointer>
#include <QTimer>

/// Shows how far the reading of files has come, and lets a person stop it or do something else
/// meanwhile.
class ReadingDialog : public Dialog {
    Q_OBJECT

public:
    ReadingDialog(QWidget *window, const QString &title);
    void setState(const QString &file, int number, int count, size_t done, size_t of);

signals:
    void stopped();

private:
    class Bar;
    Label *m_text;
    Bar *m_bar;
};

/// Asks in which languages the letters in a picture are written.
class LanguagesDialog : public Dialog {
    Q_OBJECT

public:
    LanguagesDialog(QWidget *window, const QStringList &languages, const QString &before);

signals:
    /// Such as "eng+ukr".
    void chosen(const QString &languages);
};

/// The name of a language for people, from the name that Tesseract has for it.
QString nameOfLanguage(const QString &code);

/// Reads files as texts in the background, one after the other. If the letters in one of them have
/// to be recognized, it asks for the languages first. Deletes itself.
class Conversion : public QObject {
    Q_OBJECT

public:
    struct Outcome {
        QByteArray file;
        Documents::Result result;
    };

    /// Writes Markdown files into `folder`; without a folder the texts are only read.
    Conversion(QWidget *window, Settings &settings, QList<QByteArray> files,
               const QByteArray &folder);
    ~Conversion() override;

signals:
    /// What could be read. What could not was told to the person already.
    void finished(const QList<Conversion::Outcome> &outcomes);
    void settingsChanged();

private:
    void begin(const QList<QByteArray> &files, const std::optional<QString> &languages);
    void take(const Outcome &outcome);
    void askForLanguages();
    void end();

    QWidget *m_window;
    Settings &m_settings;
    QByteArray m_folder;
    Archives::GoOn m_goOn;
    QList<Outcome> m_done;
    QList<Outcome> m_failed;
    /// These have no letters, only pictures of them.
    QList<QByteArray> m_scans;
    bool m_isRecognizing = false;
    qsizetype m_left = 0;
    QTimer m_slow;
    QPointer<ReadingDialog> m_dialog;
    /// What the dialog shows, also before it is there.
    std::function<void()> m_state;
};
