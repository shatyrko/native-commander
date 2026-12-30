#include "media_view.h"

#include "controls.h"
#include "format.h"

#include <QBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>

#ifdef NC_MEDIA
#include <QAudioOutput>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QVideoFrame>
#include <QVideoSink>
#endif

using namespace Qt::StringLiterals;

namespace {

bool isMuted = false;
bool isSilent = false;

#ifdef NC_MEDIA
QString clock(qint64 milliseconds) {
    const qint64 seconds = milliseconds / 1000;
    const QString rest = u"%1"_s.arg(seconds % 60, 2, 10, QChar(u'0'));
    return seconds < 3600 ? u"%1:%2"_s.arg(seconds / 60).arg(rest)
                          : u"%1:%2:%3"_s.arg(seconds / 3600)
                                .arg(seconds / 60 % 60, 2, 10, QChar(u'0'))
                                .arg(rest);
}
#endif

} // namespace

/// How far it has come. A click or a drag goes to another place.
class MediaView::Track : public QWidget {
public:
    explicit Track(MediaView *view) : QWidget(view), m_view(view) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(px(32));
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        const QRectF track(pxf(6), height() / 2.0 - pxf(2.5), width() - pxf(12), pxf(5));
        painter.setBrush(colors.tint(0.14));
        painter.drawRoundedRect(track, pxf(2.5), pxf(2.5));
        const qint64 length = m_view->length();
        if (length <= 0)
            return;
        const double share =
            qBound(0.0, static_cast<double>(m_view->position()) / static_cast<double>(length), 1.0);
        QRectF past = track;
        past.setWidth(track.width() * share);
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(past, pxf(2.5), pxf(2.5));
        painter.drawEllipse(past.topRight() + QPointF(0, pxf(2.5)), pxf(6), pxf(6));
    }
    void mousePressEvent(QMouseEvent *event) override { goTo(event->position().x()); }
    void mouseMoveEvent(QMouseEvent *event) override { goTo(event->position().x()); }

private:
    void goTo(double x) {
        const double share = qBound(0.0, (x - pxf(6)) / qMax(1.0, width() - pxf(12)), 1.0);
        m_view->goBy(qRound64(share * static_cast<double>(m_view->length())) - m_view->position());
    }

    MediaView *m_view;
};

MediaView::MediaView(QWidget *parent)
    : QWidget(parent), m_play(new IconButton(Icon::Play, tr("Play or Pause  P"), this)),
      m_past(new Label({}, 12, Weight::Normal, Ink::Second, this)), m_track(new Track(this)),
      m_whole(new Label({}, 12, Weight::Normal, Ink::Second, this)),
      m_speaker(new IconButton(Icon::Sound, tr("Sound  S"), this)) {
    setFocusPolicy(Qt::NoFocus);
    auto *bar = new QHBoxLayout;
    bar->setSpacing(px(6));
    for (QWidget *widget : QList<QWidget *>{m_play, m_past, m_track, m_whole, m_speaker})
        bar->addWidget(widget);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->addStretch(1);
    all->addLayout(bar);
    connect(m_play, &IconButton::clicked, this, &MediaView::playOrPause);
    connect(m_speaker, &IconButton::clicked, this, &MediaView::switchSound);
    connect(&Theme::the(), &Theme::changed, this, qOverload<>(&QWidget::update));
    updateControls();
}

MediaView::~MediaView() {
    // Nothing may be told to a view that is half gone.
#ifdef NC_MEDIA
    if (m_player)
        m_player->disconnect(this);
#endif
}

void MediaView::setSilent() {
    isSilent = true;
}

void MediaView::setMuted(bool muted) {
    isMuted = muted;
}

QRect MediaView::stage() const {
    return rect().adjusted(0, 0, 0, -px(40));
}

#ifdef NC_MEDIA

bool MediaView::isPossible() {
    return true;
}

/// The first film takes a moment longer, but the window starts without any of this.
void MediaView::make() {
    if (m_player)
        return;
    // Without a word about it, Qt tries every way in which a graphics chip can help, and the window
    // stands still for up to half a second. One of them is enough, and it takes 20 milliseconds.
    // Programs that are started from here must not see this.
    constexpr std::array ways{"QT_FFMPEG_DECODING_HW_DEVICE_TYPES",
                              "QT_FFMPEG_ENCODING_HW_DEVICE_TYPES"};
    std::array<bool, ways.size()> isOurs{};
    for (size_t i = 0; i < ways.size(); ++i)
        if ((isOurs.at(i) = !qEnvironmentVariableIsSet(ways.at(i))))
            qputenv(ways.at(i), "vaapi");
    m_player = new QMediaPlayer(this);
    for (size_t i = 0; i < ways.size(); ++i)
        if (isOurs.at(i))
            qunsetenv(ways.at(i));
    m_sink = new QVideoSink(this);
    m_player->setVideoSink(m_sink);
    if (!isSilent) {
        m_sound = new QAudioOutput(this);
        m_player->setAudioOutput(m_sound);
    }
    connect(m_sink, &QVideoSink::videoFrameChanged, this, [this] { update(stage()); });
    connect(m_player, &QMediaPlayer::positionChanged, this, [this] {
        m_past->setText(clock(position()));
        m_track->update();
    });
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this] {
        updateControls();
        emit changed();
    });
    connect(m_player, &QMediaPlayer::metaDataChanged, this, &MediaView::readFacts);
    connect(m_player, &QMediaPlayer::durationChanged, this, &MediaView::readFacts);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                const bool isThere =
                    status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia;
                if (!isThere || !std::exchange(m_isAwaited, false))
                    return;
                readFacts();
                // Without playing, the first frame is seen all the same.
                m_plays ? m_player->play() : m_player->pause();
                emit ready();
            });
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &problem) {
                if (std::exchange(m_isAwaited, false))
                    emit failed(problem);
            });
}

void MediaView::open(const QByteArray &file, bool plays) {
    make();
    close();
    if (m_sound)
        m_sound->setMuted(isMuted);
    m_isAwaited = true;
    m_plays = plays;
    m_player->setSource(QUrl::fromLocalFile(readable(file)));
}

void MediaView::leave() {
    m_isAwaited = m_goesOn = false;
    if (isPlaying())
        m_player->pause();
}

void MediaView::close() {
    m_isAwaited = m_goesOn = false;
    m_frameSize = {};
    m_title.clear();
    m_maker.clear();
    m_cover = {};
    if (!m_player || m_player->source().isEmpty())
        return;
    m_player->stop();
    m_player->setSource({});
    m_sink->setVideoFrame({});
}

void MediaView::readFacts() {
    const QMediaMetaData facts = m_player->metaData();
    m_frameSize = m_player->hasVideo() ? facts.value(QMediaMetaData::Resolution).toSize() : QSize();
    if (const int turned = facts.value(QMediaMetaData::Orientation).toInt(); turned % 180 != 0)
        m_frameSize.transpose();
    m_title = facts.stringValue(QMediaMetaData::Title);
    QStringList makers;
    for (const auto key : {QMediaMetaData::ContributingArtist, QMediaMetaData::AlbumArtist,
                           QMediaMetaData::AlbumTitle})
        if (const QString text = facts.stringValue(key); !text.isEmpty() && !makers.contains(text))
            makers << text;
    m_maker = makers.join(u"  ·  "_s);
    m_cover = facts.value(QMediaMetaData::CoverArtImage).value<QImage>();
    m_whole->setText(clock(length()));
    m_past->setText(clock(position()));
    m_track->update();
    update();
}

bool MediaView::isPlaying() const {
    return m_player && m_player->playbackState() == QMediaPlayer::PlayingState;
}

void MediaView::playOrPause() {
    if (m_player)
        isPlaying() ? m_player->pause() : m_player->play();
}

void MediaView::goBy(qint64 milliseconds) {
    if (!m_player || length() <= 0)
        return;
    // At the very end it would stop and begin anew.
    m_player->setPosition(
        qBound<qint64>(0, position() + milliseconds, qMax<qint64>(0, length() - 50)));
}

qint64 MediaView::position() const {
    return m_player ? m_player->position() : 0;
}

qint64 MediaView::length() const {
    return m_player ? m_player->duration() : 0;
}

void MediaView::switchSound() {
    isMuted = !isMuted;
    if (m_sound)
        m_sound->setMuted(isMuted);
    updateControls();
}

void MediaView::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRect stage = this->stage();
    if (!m_frameSize.isEmpty()) {
        QSizeF size = QSizeF(m_frameSize) / devicePixelRatioF();
        if (size.width() > stage.width() || size.height() > stage.height())
            size.scale(stage.size(), Qt::KeepAspectRatio);
        QRectF where({}, size);
        where.moveCenter(QRectF(stage).center());
        QPainterPath shape;
        shape.addRoundedRect(where, pxf(6), pxf(6));
        painter.setClipPath(shape);
        painter.fillRect(where, Qt::black);
        if (QVideoFrame frame = m_sink->videoFrame(); frame.isValid())
            frame.paint(&painter, where, {});
        return;
    }
    // Music has a cover, or a sign in place of it.
    const int words = px(56);
    const int side =
        qBound(0, qMin(stage.width() - px(40), stage.height() - words - px(24)), px(320));
    QRect cover(0, 0, side, side);
    cover.moveCenter({stage.center().x(), stage.top() + (stage.height() - words) / 2});
    QPainterPath shape;
    shape.addRoundedRect(cover, pxf(10), pxf(10));
    if (m_cover.isNull()) {
        painter.fillPath(shape, colors.tint(0.06));
        drawIcon(painter, cover, Icon::Music, qMin(pxf(72), side * 0.5), colors.second);
    } else {
        painter.save();
        painter.setClipPath(shape);
        QSize size = m_cover.size().scaled(cover.size(), Qt::KeepAspectRatioByExpanding);
        QRect where({}, size);
        where.moveCenter(cover.center());
        painter.drawImage(where, m_cover);
        painter.restore();
    }
    const auto write = [&](int top, const QString &text, const QFont &font, const QColor &color) {
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QRect(px(8), top, width() - px(16), px(24)), Qt::AlignCenter,
                         painter.fontMetrics().elidedText(text, Qt::ElideRight, width() - px(18)));
    };
    write(cover.bottom() + px(10), m_title, uiFont(16, Weight::Bold), colors.text);
    write(cover.bottom() + px(34), m_maker, uiFont(13), colors.second);
}

#else

bool MediaView::isPossible() {
    return false;
}
void MediaView::make() {}
void MediaView::open(const QByteArray &, bool) {}
void MediaView::leave() {}
void MediaView::close() {}
void MediaView::readFacts() {}
bool MediaView::isPlaying() const {
    return false;
}
void MediaView::playOrPause() {}
void MediaView::goBy(qint64) {}
qint64 MediaView::position() const {
    return 0;
}
qint64 MediaView::length() const {
    return 0;
}
void MediaView::switchSound() {}
void MediaView::paintEvent(QPaintEvent *) {}

#endif

void MediaView::updateControls() {
    m_play->setIcon(isPlaying() ? Icon::Pause : Icon::Play);
    m_speaker->setIcon(isMuted ? Icon::SoundOff : Icon::Sound);
}

QSize MediaView::wantedSize(const QSize &room) const {
    const int bar = px(40);
    if (m_frameSize.isEmpty())
        return QSize(px(460), px(420)).boundedTo(room);
    QSizeF size = QSizeF(m_frameSize) / devicePixelRatioF();
    const QSizeF free(room.width(), room.height() - bar);
    if (size.width() > free.width() || size.height() > free.height())
        size.scale(free, Qt::KeepAspectRatio);
    return size.toSize() + QSize(0, bar);
}

/// A click on the picture is the largest button there is.
void MediaView::mousePressEvent(QMouseEvent *event) {
    event->setAccepted(stage().contains(event->position().toPoint()));
}

void MediaView::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && stage().contains(event->position().toPoint()))
        playOrPause();
}

/// Quick View hides it for a moment while it opens. A window that is put aside goes on playing.
void MediaView::hideEvent(QHideEvent *event) {
    if (event->spontaneous() || !isPlaying())
        return;
    playOrPause();
    m_goesOn = true;
}

void MediaView::showEvent(QShowEvent *event) {
    if (!event->spontaneous() && std::exchange(m_goesOn, false) && !isPlaying())
        playOrPause();
}
