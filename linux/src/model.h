#pragma once

#include "archives.h"

#include <native_commander_documents.h>

#include <QByteArray>
#include <QImage>

#include <array>
#include <memory>

/// Something in three dimensions, read from an STL, OBJ or glTF file. It does not change, so many
/// threads may use it at once.
class Model {
public:
    /// Whether a file with this name can be one. Does not ask the disk.
    static bool isName(const QByteArray &path);
    /// Call it on a background thread. Nothing with a code if it cannot be read.
    static std::shared_ptr<const Model> read(const QByteArray &path, const Archives::GoOn &goOn,
                                             NcErrorCode &code);

    qint64 triangles() const { return m_triangles; }
    /// Width, height and depth, in whatever the file counts.
    const std::array<float, 3> &size() const { return m_size; }
    /// On nothing, in the size of the picture.
    QImage drawn(const NcView &view, const QSize &size) const;

private:
    struct Freer {
        void operator()(NcModel *model) const { nc_model_free(model); }
    };

    std::unique_ptr<NcModel, Freer> m_model;
    qint64 m_triangles = 0;
    std::array<float, 3> m_size{};
};
