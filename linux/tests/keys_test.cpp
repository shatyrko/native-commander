#include "key_set_dialog.h"
#include "settings_window.h"
#include "window_fixture.h"

#include <QSet>

/// The two sets of keys, and what a person changed in them.
class KeysTest : public WindowFixture {
    Q_OBJECT

    Commands &commands() const { return m_window->commands(); }
    QString keys(const char *id) const {
        QStringList texts;
        for (const QKeySequence &key : commands().find(QLatin1StringView(id))->keys())
            texts << key.toString(QKeySequence::PortableText);
        return texts.join(u' ');
    }
    void give(const char *id, const QString &key) const {
        commands().setKeys(QLatin1StringView(id), {QKeySequence(key)});
    }

private slots:
    void init() {
        begin();
        fill(u"from/a.txt"_s, "a");
        openTwo();
    }
    void cleanup() { end(); }

    void noKeyDoesTwoThings() {
        for (const KeySet set : {KeySet::Desktop, KeySet::Commander}) {
            commands().useSet(set);
            QMap<QString, QString> owners;
            for (const Command *command : commands().all())
                for (const QKeySequence &key : command->keys()) {
                    const QString text = key.toString(QKeySequence::PortableText);
                    QVERIFY2(!text.isEmpty(), qPrintable(command->id));
                    QVERIFY2(!owners.contains(text),
                             qPrintable(text + ": "_L1 + command->id + ", "_L1 + owners[text]));
                    owners.insert(text, command->id);
                }
            QVERIFY(commands().changedKeys().isEmpty());
        }
    }

    void theSetsDiffer() {
        QCOMPARE(commands().set(), KeySet::Commander);
        QCOMPARE(keys("file.copy"), u"F5"_s);
        commands().useSet(KeySet::Desktop);
        QCOMPARE(keys("file.copy"), u"Shift+F5"_s);
        QCOMPARE(keys("go.refresh"), u"F5 Ctrl+R"_s);
        // F3 is not the quick view here.
        const int before = m_window->paneCount();
        key(Qt::Key_F3);
        QCOMPARE(m_window->paneCount(), before + 1);
        commands().useSet(KeySet::Commander);
        QCOMPARE(keys("file.copy"), u"F5"_s);
    }

    void ownKeysStay() {
        // The quick view loses F3 by that, but did not ask for it.
        give("edit.copyPath", u"F3"_s);
        QCOMPARE(keys("file.view"), u"Space"_s);
        commands().useSet(KeySet::Desktop);
        QCOMPARE(keys("edit.copyPath"), u"F3"_s);
        QCOMPARE(keys("pane.add"), QString());
        commands().useSet(KeySet::Commander);
        QCOMPARE(keys("edit.copyPath"), u"F3"_s);
        QCOMPARE(keys("file.view"), u"Space"_s);
        QCOMPARE(keys("pane.add"), u"Ctrl+Shift+N"_s);
        commands().resetKeys();
        QCOMPARE(keys("file.view"), u"Space F3"_s);
    }

    void theFirstStartAsks() {
        QVERIFY(m_store->isNew());
        m_window->askForKeys();
        QTRY_VERIFY(dialog<KeySetCards>() && dialog<KeySetCards>()->hasFocus());
        QCOMPARE(dialog<KeySetCards>()->current(), KeySet::Commander);
        key(Qt::Key_Right);
        QCOMPARE(dialog<KeySetCards>()->current(), KeySet::Desktop);
        QCOMPARE(keys("file.copy"), u"F5"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<KeySetCards>());
        QCOMPARE(keys("file.copy"), u"Shift+F5"_s);

        // It is remembered, and nobody asks again.
        m_store->saveNow();
        m_window.reset();
        m_store = std::make_unique<Store>();
        QVERIFY(!m_store->isNew());
        QCOMPARE(m_store->settings.keySet, KeySet::Desktop);
        openTwo();
        QCOMPARE(keys("file.copy"), u"Shift+F5"_s);
        QVERIFY(commands().changedKeys().isEmpty());
    }

    void closingTheQuestionChangesNothing() {
        m_window->askForKeys();
        QTRY_VERIFY(dialog<KeySetCards>() && dialog<KeySetCards>()->hasFocus());
        key(Qt::Key_Right);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<KeySetCards>());
        QCOMPARE(commands().set(), KeySet::Commander);
        QCOMPARE(m_store->settings.keySet, KeySet::Commander);
        // But it was answered.
        m_store->saveNow();
        QVERIFY(!Store().isNew());
    }

    void theSettingsChangeTheSet() {
        run("app.keys");
        QTRY_VERIFY(dialog<SettingsWindow>());
        QTRY_VERIFY(dialog<Choice>());
        QCoreApplication::processEvents();
        Choice *choice = dialog<Choice>();
        QCOMPARE(choice->current(), 0);
        choice->setFocus();
        QTest::keyClick(choice, Qt::Key_Right);
        QCOMPARE(m_store->settings.keySet, KeySet::Desktop);
        QCOMPARE(keys("file.move"), u"Shift+F6"_s);
    }
};

QTEST_MAIN(KeysTest)
#include "keys_test.moc"
