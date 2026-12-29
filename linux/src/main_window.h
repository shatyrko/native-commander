#pragma once

#include "file_model.h"
#include "file_view.h"

#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    /// Reads the folder in the background; `opened` follows.
    void openFolder(const QByteArray &path);

    FileModel *model() { return &m_model; }
    FileView *view() { return m_view; }
    QLineEdit *filter() { return m_filter; }
    double readMilliseconds() const { return m_readMilliseconds; }

signals:
    /// `error` is empty if the folder was read.
    void opened(const QString &error);

private:
    void present(const Listing::Opened &result);
    void applyFilter(const QString &text);
    void updateStatus();

    FileModel m_model;
    FileView *m_view;
    QLineEdit *m_filter;
    QLabel *m_path;
    QLabel *m_status;
    double m_readMilliseconds = 0;
    /// Counts the calls of openFolder, so that a slow answer to an older one is ignored.
    int m_request = 0;
};
