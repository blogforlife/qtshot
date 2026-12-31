#include "platform/win/GlobalHotkeyService.h"
#include "platform/win/HotkeyMapping.h"
#include "platform/win/HotkeyRegistry.h"

#include <QApplication>
#include <QKeyCombination>
#include <QKeySequence>
#include <QSet>
#include <QString>
#include <QTest>
#include <QVector>

#include <memory>
#include <optional>
#include <utility>

#include <windows.h>

using namespace qtshot;
using namespace qtshot::hotkeys;

namespace {

HotkeySet makeChords(quint32 m1, quint32 k1, quint32 m2, quint32 k2, quint32 m3, quint32 k3)
{
    HotkeySet set{};
    set[0] = HotkeyChord{m1, k1};
    set[1] = HotkeyChord{m2, k2};
    set[2] = HotkeyChord{m3, k3};
    return set;
}

HotkeySet defaultChords()
{
    return makeChords(MOD_CONTROL, '1', MOD_CONTROL, '2', MOD_CONTROL, '3');
}

HotkeyChord chord(quint32 modifiers, quint32 virtualKey)
{
    return HotkeyChord{modifiers, virtualKey};
}

QKeySequence seq(Qt::KeyboardModifiers modifiers, Qt::Key key)
{
    return QKeySequence(QKeyCombination(modifiers, key));
}

// In-memory backend that records every native call and can be told to fail.
class FakeHotkeyBackend : public HotkeyBackend {
public:
    struct Registration {
        int id = 0;
        HotkeyChord chord;
        bool operator==(const Registration &other) const
        {
            return id == other.id && chord == other.chord;
        }
    };

    QVector<Registration> active;
    QVector<Registration> registerRequests;
    QVector<int> unregisterRequests;
    QSet<quint32> blockedVirtualKeys;
    QSet<int> blockedIds;
    QString failureReason = QStringLiteral("该组合已被其他程序占用。");
    int registerCount = 0;
    int unregisterCount = 0;

    bool registerHotkey(int id, const HotkeyChord &chord, QString *error) override
    {
        registerRequests.append(Registration{id, chord});
        if (blockedIds.contains(id) || blockedVirtualKeys.contains(chord.virtualKey)) {
            if (error)
                *error = failureReason;
            return false;
        }
        active.append(Registration{id, chord});
        return true;
    }

    void unregisterHotkey(int id) override
    {
        unregisterRequests.append(id);
        for (int i = 0; i < active.size(); ++i) {
            if (active.at(i).id == id) {
                active.removeAt(i);
                break;
            }
        }
    }

    bool hasActive(int id, const HotkeyChord &chord) const
    {
        for (const Registration &r : active) {
            if (r.id == id && r.chord == chord)
                return true;
        }
        return false;
    }
};

int idForAction(const HotkeyRegistry &registry, const FakeHotkeyBackend &backend,
                HotkeyAction action)
{
    for (const FakeHotkeyBackend::Registration &r : backend.active) {
        const std::optional<HotkeyAction> mapped = registry.actionForId(r.id);
        if (mapped.has_value() && *mapped == action)
            return r.id;
    }
    return -1;
}

} // namespace

class HotkeyMappingTest : public QObject {
    Q_OBJECT
private slots:
    void actionNames();
    void sequenceParsing_data();
    void sequenceParsing();
    void chordText();
    void sequenceSetValidation();
    void duplicateSequencesRejected();
};

void HotkeyMappingTest::actionNames()
{
    QCOMPARE(actionName(HotkeyAction::Screenshot), QStringLiteral("截图"));
    QCOMPARE(actionName(HotkeyAction::PinClipboard), QStringLiteral("贴图"));
    QCOMPARE(actionName(HotkeyAction::RestoreLastPin), QStringLiteral("恢复上次贴图"));
}

void HotkeyMappingTest::sequenceParsing_data()
{
    QTest::addColumn<QKeySequence>("sequence");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<quint32>("modifiers");
    QTest::addColumn<quint32>("virtualKey");

    QTest::newRow("ctrl+1") << QKeySequence(QStringLiteral("Ctrl+1")) << true
                            << quint32(MOD_CONTROL) << quint32('1');
    QTest::newRow("ctrl+shift+F12")
        << QKeySequence(QStringLiteral("Ctrl+Shift+F12")) << true
        << quint32(MOD_CONTROL | MOD_SHIFT) << quint32(VK_F12);
    QTest::newRow("alt+F4") << QKeySequence(QStringLiteral("Alt+F4")) << true
                            << quint32(MOD_ALT) << quint32(VK_F4);
    QTest::newRow("ctrl+alt+win+Z")
        << seq(Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier, Qt::Key_Z) << true
        << quint32(MOD_CONTROL | MOD_ALT | MOD_WIN) << quint32('Z');
    QTest::newRow("shift+Equals")
        << seq(Qt::ShiftModifier, Qt::Key_Equal) << true
        << quint32(MOD_SHIFT) << quint32(VK_OEM_PLUS);
    QTest::newRow("ctrl+comma") << seq(Qt::ControlModifier, Qt::Key_Comma) << true
                                << quint32(MOD_CONTROL) << quint32(VK_OEM_COMMA);
    QTest::newRow("alt+PageDown") << seq(Qt::AltModifier, Qt::Key_PageDown) << true
                                  << quint32(MOD_ALT) << quint32(VK_NEXT);
    QTest::newRow("ctrl+Esc") << QKeySequence(QStringLiteral("Ctrl+Esc")) << true
                              << quint32(MOD_CONTROL) << quint32(VK_ESCAPE);
    QTest::newRow("meta+3") << seq(Qt::MetaModifier, Qt::Key_3) << true
                            << quint32(MOD_WIN) << quint32('3');

    // Invalid cases.
    QTest::newRow("empty") << QKeySequence() << false << quint32(0) << quint32(0);
    QTest::newRow("no-modifier") << QKeySequence(QStringLiteral("1")) << false
                                 << quint32(0) << quint32(0);
    QTest::newRow("multi-stroke") << QKeySequence(QStringLiteral("Ctrl+1, Ctrl+2")) << false
                                  << quint32(0) << quint32(0);
    QTest::newRow("only-modifier") << QKeySequence(QStringLiteral("Ctrl+Shift")) << false
                                   << quint32(0) << quint32(0);
    QTest::newRow("unsupported-key")
        << seq(Qt::ControlModifier, Qt::Key_LaunchMail) << false << quint32(0) << quint32(0);
}

void HotkeyMappingTest::sequenceParsing()
{
    QFETCH(QKeySequence, sequence);
    QFETCH(bool, ok);
    QFETCH(quint32, modifiers);
    QFETCH(quint32, virtualKey);

    HotkeyChord chord;
    chord.modifiers = MOD_SHIFT; // must be cleared even on failure
    chord.virtualKey = VK_F24;
    QString error = QStringLiteral("stale");
    const bool result = sequenceToChord(sequence, &chord, &error);
    QCOMPARE(result, ok);
    if (ok) {
        QVERIFY(error.isEmpty());
        QCOMPARE(chord.modifiers, modifiers);
        QCOMPARE(chord.virtualKey, virtualKey);
        QVERIFY(chord.isValid());
    } else {
        QVERIFY(!error.isEmpty());
        QCOMPARE(chord.modifiers, quint32(0));
        QCOMPARE(chord.virtualKey, quint32(0));
        QVERIFY(!chord.isValid());
    }
}

void HotkeyMappingTest::chordText()
{
    QCOMPARE(chordToText(chord(MOD_CONTROL, '1')), QStringLiteral("Ctrl+1"));
    QCOMPARE(chordToText(chord(MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN, VK_F5)),
             QStringLiteral("Ctrl+Alt+Shift+Win+F5"));
    QCOMPARE(chordToText(chord(MOD_ALT, VK_SNAPSHOT)), QStringLiteral("Alt+PrintScreen"));
    QCOMPARE(chordToText(chord(MOD_CONTROL, quint32('Z'))), QStringLiteral("Ctrl+Z"));
}

void HotkeyMappingTest::sequenceSetValidation()
{
    HotkeySet chords;
    chords[0] = HotkeyChord{MOD_CONTROL, '9'};
    QString error = QStringLiteral("stale");
    QVERIFY(sequencesToChords({seq(Qt::ControlModifier, Qt::Key_1),
                               seq(Qt::ControlModifier, Qt::Key_2),
                               seq(Qt::ControlModifier, Qt::Key_3)},
                              &chords, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(chords[0].virtualKey, quint32('1'));
    QCOMPARE(chords[1].virtualKey, quint32('2'));
    QCOMPARE(chords[2].virtualKey, quint32('3'));

    // Invalid entry: out set is cleared and the failing action is named.
    error.clear();
    QVERIFY(!sequencesToChords({seq(Qt::ControlModifier, Qt::Key_1), QKeySequence(),
                                seq(Qt::ControlModifier, Qt::Key_3)},
                               &chords, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("贴图")));
    for (const HotkeyChord &chord : chords)
        QVERIFY(!chord.isValid());

    // Null output, null error: must not crash.
    QVERIFY(!sequencesToChords({QKeySequence(), QKeySequence(), QKeySequence()}, nullptr,
                               nullptr));
}

void HotkeyMappingTest::duplicateSequencesRejected()
{
    HotkeySet chords;
    chords[0] = HotkeyChord{MOD_CONTROL, '9'};
    QString error;
    QVERIFY(!sequencesToChords({seq(Qt::ControlModifier, Qt::Key_1),
                                seq(Qt::ControlModifier, Qt::Key_1),
                                seq(Qt::ControlModifier, Qt::Key_3)},
                               &chords, &error));
    QVERIFY(error.contains(QStringLiteral("冲突")));
    QVERIFY(error.contains(QStringLiteral("Ctrl+1")));
    for (const HotkeyChord &chord : chords)
        QVERIFY(!chord.isValid());

    // Duplicates are compared on the normalized Win32 chord, not on the text.
    error.clear();
    QVERIFY(!sequencesToChords({seq(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F1),
                                seq(Qt::AltModifier | Qt::ControlModifier, Qt::Key_F1),
                                seq(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F3)},
                               &chords, &error));
    QVERIFY(error.contains(QStringLiteral("冲突")));

    // Same key with a different modifier is not a duplicate.
    error.clear();
    QVERIFY(sequencesToChords({seq(Qt::ControlModifier, Qt::Key_1),
                               seq(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_1),
                               seq(Qt::ControlModifier, Qt::Key_3)},
                              &chords, &error));
    QVERIFY(error.isEmpty());
}

class HotkeyRegistryTest : public QObject {
    Q_OBJECT
private slots:
    void initialState();
    void registerThree();
    void inputValidation();
    void rollbackOnRegistrationFailure();
    void swapReusesIdsWithoutReregistering();
    void failedSwapKeepsOldBindings();
    void partialOverlap();
    void suspendAndResume();
    void resumeFailureIsPartialAndReported();
    void destructorUnregisters();
    void repeatedRebindsKeepIdsUnique();
};

void HotkeyRegistryTest::initialState()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(!registry.isSuspended());
    QCOMPARE(registry.activeCount(), 0);
    QVERIFY(!registry.hasBinding(HotkeyAction::Screenshot));
    QVERIFY(!registry.bindingFor(HotkeyAction::Screenshot).isValid());
    QVERIFY(!registry.actionForId(0x4A00).has_value());
    QVERIFY(backend.registerRequests.isEmpty());
}

void HotkeyRegistryTest::registerThree()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QString error = QStringLiteral("stale");
    const HotkeySet chords = defaultChords();
    QVERIFY(registry.setHotkeys(chords, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(registry.activeCount(), 3);
    QCOMPARE(backend.active.size(), 3);
    QCOMPARE(backend.registerRequests.size(), 3);
    QVERIFY(backend.unregisterRequests.isEmpty());

    QSet<int> ids;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const HotkeyAction action = static_cast<HotkeyAction>(i);
        QVERIFY(registry.hasBinding(action));
        QCOMPARE(registry.bindingFor(action), chords.at(static_cast<size_t>(i)));
        for (const FakeHotkeyBackend::Registration &r : backend.active) {
            if (registry.actionForId(r.id) == std::optional<HotkeyAction>(action)) {
                QVERIFY(r.chord == chords.at(static_cast<size_t>(i)));
                ids.insert(r.id);
            }
        }
    }
    QCOMPARE(ids.size(), 3);
    QVERIFY(!registry.actionForId(0x7FFF).has_value());
}

void HotkeyRegistryTest::inputValidation()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QString error;

    HotkeySet invalid = defaultChords();
    invalid[1] = HotkeyChord{0, '2'};
    QVERIFY(!registry.setHotkeys(invalid, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(registry.activeCount(), 0);
    QVERIFY(backend.registerRequests.isEmpty());

    invalid = defaultChords();
    invalid[2] = HotkeyChord{MOD_ALT, 0};
    error.clear();
    QVERIFY(!registry.setHotkeys(invalid, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(backend.registerRequests.isEmpty());

    HotkeySet duplicate = makeChords(MOD_CONTROL, '1', MOD_CONTROL, '1', MOD_CONTROL, '3');
    error.clear();
    QVERIFY(!registry.setHotkeys(duplicate, &error));
    QVERIFY(error.contains(QStringLiteral("冲突")));
    QVERIFY(backend.registerRequests.isEmpty());

    // Duplicate by modifiers AND key: Ctrl+1 vs Shift+1-modified Ctrl+1 is not duplicate;
    // same win32 chord expressed with modifier bits in a different order is.
    duplicate = makeChords(MOD_CONTROL, '1', MOD_SHIFT | MOD_CONTROL, VK_F2, MOD_CONTROL, '1');
    QVERIFY(!registry.setHotkeys(duplicate, &error));
    QCOMPARE(registry.activeCount(), 0);

    // A registry with no backend reports an error instead of crashing.
    HotkeyRegistry noBackend(nullptr);
    error.clear();
    QVERIFY(!noBackend.setHotkeys(defaultChords(), &error));
    QVERIFY(!error.isEmpty());
}

void HotkeyRegistryTest::rollbackOnRegistrationFailure()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QString error;
    QVERIFY(registry.setHotkeys(defaultChords(), &error));
    const QVector<FakeHotkeyBackend::Registration> before = backend.active;
    const int id1 = idForAction(registry, backend, HotkeyAction::Screenshot);
    const int id2 = idForAction(registry, backend, HotkeyAction::PinClipboard);
    const int id3 = idForAction(registry, backend, HotkeyAction::RestoreLastPin);
    QVERIFY(id1 > 0 && id2 > 0 && id3 > 0);
    const int registersBefore = backend.registerRequests.size();
    const int unregistersBefore = backend.unregisterRequests.size();

    backend.blockedVirtualKeys.insert('W');
    const HotkeySet next = makeChords(MOD_CONTROL, 'Q', MOD_CONTROL, 'W', MOD_CONTROL, 'E');
    error.clear();
    QVERIFY(!registry.setHotkeys(next, &error));
    QVERIFY(error.contains(QStringLiteral("Ctrl+W")));
    QVERIFY(error.contains(QStringLiteral("该组合已被其他程序占用")));

    // Old bindings are untouched (same ids, same chords).
    QVERIFY(backend.active == before);
    QCOMPARE(registry.activeCount(), 3);
    QCOMPARE(idForAction(registry, backend, HotkeyAction::Screenshot), id1);
    QCOMPARE(idForAction(registry, backend, HotkeyAction::PinClipboard), id2);
    QCOMPARE(idForAction(registry, backend, HotkeyAction::RestoreLastPin), id3);
    QVERIFY(registry.hasBinding(HotkeyAction::Screenshot));
    QCOMPARE(registry.bindingFor(HotkeyAction::Screenshot), chord(MOD_CONTROL, '1'));

    // Ctrl+Q was registered and then rolled back; Ctrl+W failed; Ctrl+E was never tried.
    QCOMPARE(backend.registerRequests.size(), registersBefore + 2);
    QCOMPARE(backend.unregisterRequests.size(), unregistersBefore + 1);
    for (const FakeHotkeyBackend::Registration &r : backend.registerRequests) {
        if (r.chord.virtualKey == 'Q') {
            QVERIFY(!backend.hasActive(r.id, r.chord));
        }
    }

    // Error output is optional.
    QVERIFY(!registry.setHotkeys(next, nullptr));
    QVERIFY(backend.active == before);
}

void HotkeyRegistryTest::swapReusesIdsWithoutReregistering()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
    const int shotId = idForAction(registry, backend, HotkeyAction::Screenshot);
    const int pinId = idForAction(registry, backend, HotkeyAction::PinClipboard);
    const int lastId = idForAction(registry, backend, HotkeyAction::RestoreLastPin);
    QCOMPARE(backend.registerRequests.size(), 3);
    QVERIFY(backend.unregisterRequests.isEmpty());

    const HotkeySet swapped = makeChords(MOD_CONTROL, '2', MOD_CONTROL, '1', MOD_CONTROL, '3');
    QString error = QStringLiteral("stale");
    QVERIFY(registry.setHotkeys(swapped, &error));
    QVERIFY(error.isEmpty());
    // No native registration/unregistration was needed for a pure permutation.
    QCOMPARE(backend.active.size(), 3);
    QCOMPARE(backend.registerRequests.size(), 3);
    QVERIFY(backend.unregisterRequests.isEmpty());
    // The native id stays attached to its chord (no native calls needed); only
    // the id -> action mapping changes.
    QVERIFY(backend.hasActive(shotId, chord(MOD_CONTROL, '1')));
    QVERIFY(backend.hasActive(pinId, chord(MOD_CONTROL, '2')));
    QVERIFY(backend.hasActive(lastId, chord(MOD_CONTROL, '3')));
    // The action -> id mapping follows the action, the native id follows the chord.
    QCOMPARE(idForAction(registry, backend, HotkeyAction::Screenshot), pinId);
    QCOMPARE(idForAction(registry, backend, HotkeyAction::PinClipboard), shotId);
    QCOMPARE(idForAction(registry, backend, HotkeyAction::RestoreLastPin), lastId);
    QCOMPARE(registry.actionForId(pinId), std::optional<HotkeyAction>(HotkeyAction::Screenshot));
    QCOMPARE(registry.actionForId(shotId), std::optional<HotkeyAction>(HotkeyAction::PinClipboard));
}

void HotkeyRegistryTest::failedSwapKeepsOldBindings()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
    const QVector<FakeHotkeyBackend::Registration> before = backend.active;
    const int registersBefore = backend.registerRequests.size();
    const int unregistersBefore = backend.unregisterRequests.size();

    // Ctrl+2 is already active and would be reused; Ctrl+X is new and fails.
    backend.blockedVirtualKeys.insert('X');
    const HotkeySet next = makeChords(MOD_CONTROL, '2', MOD_CONTROL, 'X', MOD_CONTROL, '3');
    QString error;
    QVERIFY(!registry.setHotkeys(next, &error));
    QVERIFY(error.contains(QStringLiteral("Ctrl+X")));
    QVERIFY(backend.active == before);
    QCOMPARE(registry.activeCount(), 3);
    QCOMPARE(backend.registerRequests.size(), registersBefore + 1);
    QCOMPARE(backend.unregisterRequests.size(), unregistersBefore);
    QCOMPARE(registry.actionForId(idForAction(registry, backend, HotkeyAction::Screenshot)),
             std::optional<HotkeyAction>(HotkeyAction::Screenshot));
    QCOMPARE(registry.bindingFor(HotkeyAction::Screenshot), chord(MOD_CONTROL, '1'));
}

void HotkeyRegistryTest::partialOverlap()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
    const int keepId = idForAction(registry, backend, HotkeyAction::Screenshot);
    const int registersBefore = backend.registerRequests.size();

    const HotkeySet next = makeChords(MOD_CONTROL, '1', MOD_CONTROL, '4', MOD_CONTROL, '5');
    QVERIFY(registry.setHotkeys(next, nullptr));
    QCOMPARE(backend.active.size(), 3);
    QCOMPARE(backend.registerRequests.size(), registersBefore + 2);
    QCOMPARE(backend.unregisterRequests.size(), 2);
    QVERIFY(backend.hasActive(keepId, chord(MOD_CONTROL, '1')));
    QCOMPARE(idForAction(registry, backend, HotkeyAction::Screenshot), keepId);
    QCOMPARE(registry.bindingFor(HotkeyAction::PinClipboard), chord(MOD_CONTROL, '4'));
    QCOMPARE(registry.bindingFor(HotkeyAction::RestoreLastPin), chord(MOD_CONTROL, '5'));
}

void HotkeyRegistryTest::suspendAndResume()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
    const int unregistersBefore = backend.unregisterRequests.size();

    QString error = QStringLiteral("stale");
    registry.setSuspended(true, &error);
    QVERIFY(error.isEmpty());
    QVERIFY(registry.isSuspended());
    QVERIFY(backend.active.isEmpty());
    QCOMPARE(registry.activeCount(), 0);
    QVERIFY(!registry.hasBinding(HotkeyAction::Screenshot));
    QCOMPARE(backend.unregisterRequests.size(), unregistersBefore + 3);

    // Suspending again is a no-op.
    registry.setSuspended(true, &error);
    QCOMPARE(backend.unregisterRequests.size(), unregistersBefore + 3);

    // Changing the desired set while suspended performs no native calls.
    const int registersWhileSuspended = backend.registerRequests.size();
    const HotkeySet next = makeChords(MOD_CONTROL, '4', MOD_CONTROL, '5', MOD_CONTROL, '6');
    QVERIFY(registry.setHotkeys(next, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(backend.registerRequests.size(), registersWhileSuspended);
    QVERIFY(backend.active.isEmpty());

    error = QStringLiteral("stale");
    registry.setSuspended(false, &error);
    QVERIFY(error.isEmpty());
    QVERIFY(!registry.isSuspended());
    QCOMPARE(registry.activeCount(), 3);
    QCOMPARE(backend.active.size(), 3);
    QCOMPARE(backend.registerRequests.size(), registersWhileSuspended + 3);
    for (int i = 0; i < kHotkeyCount; ++i) {
        const HotkeyAction action = static_cast<HotkeyAction>(i);
        QCOMPARE(registry.bindingFor(action), next.at(static_cast<size_t>(i)));
        QVERIFY(idForAction(registry, backend, action) > 0);
    }

    // Resuming when not suspended is a no-op.
    const int registersBefore = backend.registerRequests.size();
    registry.setSuspended(false, &error);
    QCOMPARE(backend.registerRequests.size(), registersBefore);
}

void HotkeyRegistryTest::resumeFailureIsPartialAndReported()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
    registry.setSuspended(true);

    backend.blockedVirtualKeys.insert('2');
    QString error;
    registry.setSuspended(false, &error);
    QVERIFY(!registry.isSuspended());
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("恢复")));
    QVERIFY(error.contains(QStringLiteral("Ctrl+2")));
    QVERIFY(error.contains(QStringLiteral("贴图")));
    // The two registrable actions stay active and are mapped correctly.
    QCOMPARE(registry.activeCount(), 2);
    QCOMPARE(backend.active.size(), 2);
    QVERIFY(registry.hasBinding(HotkeyAction::Screenshot));
    QVERIFY(!registry.hasBinding(HotkeyAction::PinClipboard));
    QVERIFY(registry.hasBinding(HotkeyAction::RestoreLastPin));
    QVERIFY(!registry.bindingFor(HotkeyAction::PinClipboard).isValid());
    const int shotId = idForAction(registry, backend, HotkeyAction::Screenshot);
    const int lastId = idForAction(registry, backend, HotkeyAction::RestoreLastPin);
    QVERIFY(shotId > 0 && lastId > 0 && shotId != lastId);
    QCOMPARE(registry.actionForId(shotId), std::optional<HotkeyAction>(HotkeyAction::Screenshot));
    QCOMPARE(registry.actionForId(lastId),
             std::optional<HotkeyAction>(HotkeyAction::RestoreLastPin));

    // Retrying resume when already resumed does nothing.
    backend.blockedVirtualKeys.clear();
    error.clear();
    registry.setSuspended(false, &error);
    QVERIFY(error.isEmpty());
    QCOMPARE(registry.activeCount(), 2);
}

void HotkeyRegistryTest::destructorUnregisters()
{
    FakeHotkeyBackend backend;
    int ids[3] = {0, 0, 0};
    {
        HotkeyRegistry registry(&backend);
        QVERIFY(registry.setHotkeys(defaultChords(), nullptr));
        QCOMPARE(backend.active.size(), 3);
        for (int i = 0; i < 3; ++i)
            ids[i] = backend.active.at(i).id;
    }
    QVERIFY(backend.active.isEmpty());
    for (int id : ids) {
        QVERIFY(backend.unregisterRequests.contains(id));
    }
}

void HotkeyRegistryTest::repeatedRebindsKeepIdsUnique()
{
    FakeHotkeyBackend backend;
    HotkeyRegistry registry(&backend);
    for (quint32 k = 0; k < 10; ++k) {
        const quint32 offset = k * 3;
        const HotkeySet next = makeChords(MOD_CONTROL, 'A' + offset, MOD_CONTROL, 'B' + offset,
                                          MOD_CONTROL, 'C' + offset);
        QVERIFY(registry.setHotkeys(next, nullptr));
        QCOMPARE(registry.activeCount(), 3);
        QSet<int> ids;
        for (const FakeHotkeyBackend::Registration &r : backend.active)
            ids.insert(r.id);
        QCOMPARE(ids.size(), 3);
    }
}

class GlobalHotkeyServiceTest : public QObject {
    Q_OBJECT
private slots:
    void validateHelpers();
    void registerAndActivateThroughNativeFilter();
    void invalidInputLeavesPreviousBindings();
    void rollbackKeepsPreviousBindingsActive();
    void suspendAndResumeEmitsRegistrationFailed();
    void setWhileSuspendedTakesEffectOnResume();
    void destructorUnregistersAndRemovesFilter();
};

void GlobalHotkeyServiceTest::validateHelpers()
{
    QString error = QStringLiteral("stale");
    QVERIFY(GlobalHotkeyService::validateSequence(QKeySequence(QStringLiteral("Ctrl+1")), &error));
    QVERIFY(error.isEmpty());
    QVERIFY(!GlobalHotkeyService::validateSequence(QKeySequence(QStringLiteral("1")), &error));
    QVERIFY(!error.isEmpty());

    error = QStringLiteral("stale");
    QVERIFY(GlobalHotkeyService::validateSequences(
        QKeySequence(QStringLiteral("Ctrl+1")), QKeySequence(QStringLiteral("Ctrl+2")),
        QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(error.isEmpty());
    QVERIFY(!GlobalHotkeyService::validateSequences(
        QKeySequence(QStringLiteral("Ctrl+1")), QKeySequence(QStringLiteral("Ctrl+1")),
        QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(error.contains(QStringLiteral("冲突")));
}

void GlobalHotkeyServiceTest::registerAndActivateThroughNativeFilter()
{
    auto owned = std::make_unique<FakeHotkeyBackend>();
    FakeHotkeyBackend *backend = owned.get();
    GlobalHotkeyService service(std::move(owned));

    QVector<HotkeyAction> received;
    QObject::connect(&service, &GlobalHotkeyService::activated,
                     [&received](HotkeyAction action) { received.append(action); });

    QString error = QStringLiteral("stale");
    QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                               QKeySequence(QStringLiteral("Ctrl+2")),
                               QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(error.isEmpty());
    QVERIFY(!service.isSuspended());
    QCOMPARE(backend->active.size(), 3);

    // New chords are registered in action order.
    const int shotId = backend->registerRequests.at(0).id;
    const int pinId = backend->registerRequests.at(1).id;
    const int lastId = backend->registerRequests.at(2).id;
    QVERIFY(shotId != pinId && pinId != lastId && shotId != lastId);

    qintptr result = 0;
    MSG msg{};
    msg.message = WM_HOTKEY;
    msg.wParam = static_cast<WPARAM>(pinId);
    QVERIFY(service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QCOMPARE(received, QVector<HotkeyAction>{HotkeyAction::PinClipboard});

    msg.wParam = static_cast<WPARAM>(shotId);
    QVERIFY(service.nativeEventFilter(QByteArrayLiteral("windows_dispatcher_MSG"), &msg, &result));
    msg.wParam = static_cast<WPARAM>(lastId);
    QVERIFY(service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QCOMPARE(received, (QVector<HotkeyAction>{HotkeyAction::PinClipboard, HotkeyAction::Screenshot,
                                              HotkeyAction::RestoreLastPin}));

    // Foreign ids / other messages / other event types are ignored.
    msg.wParam = 0x7FFE;
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    msg.wParam = static_cast<WPARAM>(shotId);
    msg.message = WM_APP;
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    msg.message = WM_HOTKEY;
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("xcb_generic_event_t"), &msg, &result));
    QCOMPARE(received.size(), 3);
}

void GlobalHotkeyServiceTest::invalidInputLeavesPreviousBindings()
{
    auto owned = std::make_unique<FakeHotkeyBackend>();
    FakeHotkeyBackend *backend = owned.get();
    GlobalHotkeyService service(std::move(owned));
    QString error;
    QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                               QKeySequence(QStringLiteral("Ctrl+2")),
                               QKeySequence(QStringLiteral("Ctrl+3")), &error));
    const QVector<FakeHotkeyBackend::Registration> before = backend->active;
    const int registerCount = backend->registerRequests.size();

    error = QStringLiteral("stale");
    QVERIFY(!service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                                QKeySequence(QStringLiteral("Ctrl+1")),
                                QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("冲突")));

    error.clear();
    QVERIFY(!service.setHotkeys(QStringLiteral("1").isEmpty() ? QKeySequence()
                                                               : QKeySequence(QStringLiteral("1")),
                                QKeySequence(QStringLiteral("Ctrl+2")),
                                QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(!error.isEmpty());

    error = QStringLiteral("stale");
    QVERIFY(!service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+K, Ctrl+C")),
                                QKeySequence(QStringLiteral("Ctrl+2")),
                                QKeySequence(QStringLiteral("Ctrl+3")), &error));
    QVERIFY(!error.isEmpty());

    QVERIFY(backend->active == before);
    QCOMPARE(backend->registerRequests.size(), registerCount);
    QVERIFY(backend->unregisterRequests.isEmpty());
}

void GlobalHotkeyServiceTest::rollbackKeepsPreviousBindingsActive()
{
    auto owned = std::make_unique<FakeHotkeyBackend>();
    FakeHotkeyBackend *backend = owned.get();
    GlobalHotkeyService service(std::move(owned));
    QVector<HotkeyAction> received;
    QObject::connect(&service, &GlobalHotkeyService::activated,
                     [&received](HotkeyAction action) { received.append(action); });

    QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                               QKeySequence(QStringLiteral("Ctrl+2")),
                               QKeySequence(QStringLiteral("Ctrl+3")), nullptr));
    const QVector<FakeHotkeyBackend::Registration> before = backend->active;
    const int shotId = backend->registerRequests.at(0).id;

    backend->blockedVirtualKeys.insert('9');
    QString error;
    QVERIFY(!service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+7")),
                                QKeySequence(QStringLiteral("Ctrl+8")),
                                QKeySequence(QStringLiteral("Ctrl+9")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("Ctrl+9")));
    QVERIFY(backend->active == before);

    // The old screenshot hotkey still activates.
    MSG msg{};
    msg.message = WM_HOTKEY;
    msg.wParam = static_cast<WPARAM>(shotId);
    qintptr result = 0;
    QVERIFY(service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QCOMPARE(received, QVector<HotkeyAction>{HotkeyAction::Screenshot});
}

void GlobalHotkeyServiceTest::suspendAndResumeEmitsRegistrationFailed()
{
    auto owned = std::make_unique<FakeHotkeyBackend>();
    FakeHotkeyBackend *backend = owned.get();
    GlobalHotkeyService service(std::move(owned));
    QStringList failures;
    QObject::connect(&service, &GlobalHotkeyService::registrationFailed,
                     [&failures](const QString &message) { failures.append(message); });

    QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                               QKeySequence(QStringLiteral("Ctrl+2")),
                               QKeySequence(QStringLiteral("Ctrl+3")), nullptr));
    service.setSuspended(true);
    QVERIFY(service.isSuspended());
    QVERIFY(backend->active.isEmpty());
    QVERIFY(failures.isEmpty());

    service.setSuspended(false);
    QVERIFY(!service.isSuspended());
    QCOMPARE(backend->active.size(), 3);
    QVERIFY(failures.isEmpty());

    service.setSuspended(true);
    backend->blockedVirtualKeys.insert('3');
    service.setSuspended(false);
    QVERIFY(!service.isSuspended());
    QCOMPARE(failures.size(), 1);
    QVERIFY(failures.first().contains(QStringLiteral("恢复")));
    QVERIFY(failures.first().contains(QStringLiteral("Ctrl+3")));
    QCOMPARE(backend->active.size(), 2);
}

void GlobalHotkeyServiceTest::setWhileSuspendedTakesEffectOnResume()
{
    auto owned = std::make_unique<FakeHotkeyBackend>();
    FakeHotkeyBackend *backend = owned.get();
    GlobalHotkeyService service(std::move(owned));
    QStringList failures;
    QObject::connect(&service, &GlobalHotkeyService::registrationFailed,
                     [&failures](const QString &message) { failures.append(message); });

    service.setSuspended(true);
    QVERIFY(service.isSuspended());
    QString error;
    QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+4")),
                               QKeySequence(QStringLiteral("Ctrl+5")),
                               QKeySequence(QStringLiteral("Ctrl+6")), &error));
    QVERIFY(error.isEmpty());
    QVERIFY(backend->registerRequests.isEmpty());
    // Validation still applies while suspended.
    error.clear();
    QVERIFY(!service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+4")),
                                QKeySequence(QStringLiteral("Ctrl+4")),
                                QKeySequence(QStringLiteral("Ctrl+6")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(backend->registerRequests.isEmpty());

    service.setSuspended(false);
    QVERIFY(!service.isSuspended());
    QVERIFY(failures.isEmpty());
    QCOMPARE(backend->registerRequests.size(), 3);
    QCOMPARE(backend->registerRequests.at(0).chord.virtualKey, quint32('4'));
    QCOMPARE(backend->registerRequests.at(1).chord.virtualKey, quint32('5'));
    QCOMPARE(backend->registerRequests.at(2).chord.virtualKey, quint32('6'));
    QCOMPARE(backend->active.size(), 3);

    QVector<HotkeyAction> received;
    QObject::connect(&service, &GlobalHotkeyService::activated,
                     [&received](HotkeyAction action) { received.append(action); });
    MSG msg{};
    msg.message = WM_HOTKEY;
    msg.wParam = static_cast<WPARAM>(backend->registerRequests.at(1).id);
    qintptr result = 0;
    QVERIFY(service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QCOMPARE(received, QVector<HotkeyAction>{HotkeyAction::PinClipboard});
}

void GlobalHotkeyServiceTest::destructorUnregistersAndRemovesFilter()
{
    FakeHotkeyBackend *backend = nullptr;
    {
        auto owned = std::make_unique<FakeHotkeyBackend>();
        backend = owned.get();
        GlobalHotkeyService service(std::move(owned));
        QVERIFY(service.setHotkeys(QKeySequence(QStringLiteral("Ctrl+1")),
                                   QKeySequence(QStringLiteral("Ctrl+2")),
                                   QKeySequence(QStringLiteral("Ctrl+3")), nullptr));
        QCOMPARE(backend->active.size(), 3);
    }
    QVERIFY(backend->active.isEmpty());
    QCOMPARE(backend->unregisterRequests.size(), 3);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    int failures = 0;
    HotkeyMappingTest mapping;
    failures += QTest::qExec(&mapping, argc, argv);
    HotkeyRegistryTest registry;
    failures += QTest::qExec(&registry, argc, argv);
    GlobalHotkeyServiceTest service;
    failures += QTest::qExec(&service, argc, argv);
    return failures == 0 ? 0 : 1;
}

#include "tst_hotkeys.moc"
