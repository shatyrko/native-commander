#include "model.h"

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

} // namespace

bool Model::isName(const QByteArray &path) {
    return nc_model_is_name(bytes(path), static_cast<size_t>(path.size()));
}

std::shared_ptr<const Model> Model::read(const QByteArray &path, const Archives::GoOn &goOn,
                                         NcErrorCode &code) {
    const NcGoOn ask = [](void *context) {
        return static_cast<const std::atomic<bool> *>(context)->load();
    };
    NcError error{};
    auto model = std::make_shared<Model>();
    model->m_model.reset(nc_model_open(bytes(path), static_cast<size_t>(path.size()),
                                       goOn ? ask : nullptr, goOn.get(), &error));
    code = static_cast<NcErrorCode>(error.code);
    if (!model->m_model)
        return nullptr;
    model->m_triangles =
        static_cast<qint64>(nc_model_triangles(model->m_model.get(), model->m_size.data()));
    return model;
}

QImage Model::drawn(const NcView &view, const QSize &size) const {
    QImage picture(size, QImage::Format_ARGB32_Premultiplied);
    // The rows of a picture with four bytes for each point have no gaps.
    if (!picture.isNull())
        nc_model_draw(m_model.get(), &view, reinterpret_cast<uint32_t *>(picture.bits()),
                      static_cast<size_t>(size.width()), static_cast<size_t>(size.height()));
    return picture;
}
