#pragma once

#include <QImage>
#include <QWidget>

class IconButton;
class Label;
class QAudioOutput;
class QMediaPlayer;
class QVideoSink;

/// Plays a film or music, with a line to go to another place in it.
class MediaView : public QWidget {
    Q_OBJECT

public:
    explicit MediaView(QWidget *parent = nullptr);
    ~MediaView() override;

    /// Whether this build can play anything at all.
    static bool isPossible();
    /// Whether films and music have no sound, for every view from now on.
    static void setMuted(bool muted);
    /// The sound of the computer is not even asked for. For tests, which nobody should hear.
    static void setSilent();

    /// `ready` follows, or `failed`.
    void open(const QByteArray &file, bool plays);
    /// Something else will be shown. It is quiet, and neither `ready` nor `failed` follows.
    void leave();
    /// Lets go of the file.
    void close();
    /// `open` has not answered yet.
    bool isAwaited() const { return m_isAwaited; }

    bool isPlaying() const;
    void playOrPause();
    void goBy(qint64 milliseconds);
    void switchSound();
    qint64 position() const;
    qint64 length() const;
    /// Of a film; empty for music.
    QSize frameSize() const { return m_frameSize; }
    /// Of the music, and who has made it.
    const QString &title() const { return m_title; }
    /// The size at which a film has all of its points, if there is so much room.
    QSize wantedSize(const QSize &room) const;

signals:
    void ready();
    void failed(const QString &problem);
    /// It is known what the file is, or it plays now, or it no longer does.
    void changed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    class Track;

    void make();
    void readFacts();
    void updateControls();
    QRect stage() const;

    QMediaPlayer *m_player = nullptr; ///< Made for the first file.
    QVideoSink *m_sink = nullptr;
    QAudioOutput *m_sound = nullptr;
    IconButton *m_play;
    Label *m_past;
    Track *m_track;
    Label *m_whole;
    IconButton *m_speaker;
    QSize m_frameSize;
    QString m_title;
    QString m_maker;
    QImage m_cover;
    bool m_isAwaited = false; ///< Neither `ready` nor `failed` was said yet.
    bool m_plays = false;     ///< As soon as it is ready.
    bool m_goesOn = false;    ///< When it is seen again.
};
