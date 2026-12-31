#include "platform/win/HotkeyRegistry.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <array>
#include <utility>

namespace qtshot::hotkeys {
namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

constexpr std::array<HotkeyAction, kHotkeyCount> kActions = {
    HotkeyAction::Screenshot, HotkeyAction::PinClipboard, HotkeyAction::RestoreLastPin};

QString failureDetail(const QString &reason)
{
    const QString trimmed = reason.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("该组合可能已被其他程序占用。") : trimmed;
}

} // namespace

HotkeyRegistry::HotkeyRegistry(HotkeyBackend *backend)
    : m_backend(backend)
{
}

HotkeyRegistry::~HotkeyRegistry()
{
    releaseAll();
}

void HotkeyRegistry::releaseAll()
{
    if (m_backend) {
        for (const Binding &binding : std::as_const(m_bindings))
            m_backend->unregisterHotkey(binding.id);
    }
    m_bindings.clear();
}

int HotkeyRegistry::indexOfChord(const HotkeyChord &chord) const
{
    for (int i = 0; i < m_bindings.size(); ++i) {
        if (m_bindings.at(i).chord == chord)
            return i;
    }
    return -1;
}

int HotkeyRegistry::indexOfAction(HotkeyAction action) const
{
    for (int i = 0; i < m_bindings.size(); ++i) {
        if (m_bindings.at(i).action == action)
            return i;
    }
    return -1;
}

int HotkeyRegistry::allocateId() const
{
    for (;;) {
        const int id = m_nextId;
        m_nextId = m_nextId >= 0x7FFE ? 0x4A00 : m_nextId + 1;
        bool inUse = false;
        for (const Binding &binding : m_bindings) {
            if (binding.id == id) {
                inUse = true;
                break;
            }
        }
        if (!inUse)
            return id;
    }
}

bool HotkeyRegistry::setHotkeys(const HotkeySet &chords, QString *error)
{
    if (error)
        error->clear();

    for (int i = 0; i < kHotkeyCount; ++i) {
        if (!chords[static_cast<size_t>(i)].isValid()) {
            setError(error, QStringLiteral("热键映射无效：每个操作都必须包含至少一个修饰键和一个非修饰键。"));
            return false;
        }
    }
    for (int i = 0; i < kHotkeyCount; ++i) {
        for (int j = i + 1; j < kHotkeyCount; ++j) {
            if (chords[static_cast<size_t>(i)] == chords[static_cast<size_t>(j)]) {
                setError(error, QStringLiteral("热键冲突：“%1”和“%2”使用了相同的按键（%3）。")
                                    .arg(actionName(kActions[static_cast<size_t>(i)]),
                                         actionName(kActions[static_cast<size_t>(j)]),
                                         chordToText(chords[static_cast<size_t>(i)])));
                return false;
            }
        }
    }
    if (!m_backend) {
        setError(error, QStringLiteral("热键注册失败：系统后端不可用。"));
        return false;
    }

    // While suspended nothing is registered; remember the new desired set for
    // the next resume.
    if (m_suspended) {
        m_desired = chords;
        m_hasDesired = true;
        return true;
    }

    struct Pending {
        int id = 0;
        HotkeyChord chord;
        HotkeyAction action = HotkeyAction::Screenshot;
    };
    QVector<Pending> pending;

    // Phase 1: acquire every chord that is not already active, using fresh ids
    // while all old bindings remain registered. Any failure rolls back only the
    // registrations made in this phase; old bindings are untouched.
    for (int i = 0; i < kHotkeyCount; ++i) {
        const HotkeyChord &chord = chords[static_cast<size_t>(i)];
        if (indexOfChord(chord) >= 0)
            continue; // already active (same or different action): will be reused
        bool alreadyPending = false;
        for (const Pending &p : std::as_const(pending)) {
            if (p.chord == chord) {
                alreadyPending = true;
                break;
            }
        }
        if (alreadyPending)
            continue;

        int id = 0;
        for (;;) {
            id = allocateId();
            bool clash = false;
            for (const Pending &p : std::as_const(pending)) {
                if (p.id == id) {
                    clash = true;
                    break;
                }
            }
            if (!clash)
                break;
        }

        QString reason;
        if (!m_backend->registerHotkey(id, chord, &reason)) {
            for (const Pending &p : std::as_const(pending))
                m_backend->unregisterHotkey(p.id);
            setError(error, QStringLiteral("注册“%1”热键（%2）失败：%3")
                                .arg(actionName(kActions[static_cast<size_t>(i)]),
                                     chordToText(chord), failureDetail(reason)));
            return false;
        }
        pending.append(Pending{id, chord, kActions[static_cast<size_t>(i)]});
    }

    // Phase 2: every new chord is registered. Build the committed binding table
    // (reusing ids of still-desired active chords) and release obsolete ids.
    QVector<Binding> next;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const HotkeyChord &chord = chords[static_cast<size_t>(i)];
        Binding binding;
        binding.chord = chord;
        binding.action = kActions[static_cast<size_t>(i)];
        const int existing = indexOfChord(chord);
        if (existing >= 0) {
            binding.id = m_bindings.at(existing).id;
        } else {
            for (const Pending &p : std::as_const(pending)) {
                if (p.chord == chord) {
                    binding.id = p.id;
                    break;
                }
            }
        }
        next.append(binding);
    }

    for (const Binding &old : std::as_const(m_bindings)) {
        bool stillUsed = false;
        for (const Binding &kept : std::as_const(next)) {
            if (kept.id == old.id) {
                stillUsed = true;
                break;
            }
        }
        if (!stillUsed)
            m_backend->unregisterHotkey(old.id);
    }

    m_bindings = next;
    m_desired = chords;
    m_hasDesired = true;
    return true;
}

void HotkeyRegistry::setSuspended(bool suspended, QString *error)
{
    if (error)
        error->clear();

    if (suspended) {
        if (m_suspended)
            return;
        releaseAll();
        m_suspended = true;
        return;
    }

    if (!m_suspended)
        return;
    m_suspended = false;

    if (!m_hasDesired || !m_backend)
        return;

    // Best-effort re-registration of the remembered desired set. Chords that
    // can be registered stay active; failures are summarised in `error`.
    QVector<Binding> restored;
    QStringList failures;
    for (int i = 0; i < kHotkeyCount; ++i) {
        const HotkeyChord &chord = m_desired[static_cast<size_t>(i)];
        if (!chord.isValid())
            continue;

        int id = 0;
        for (;;) {
            id = allocateId();
            bool clash = false;
            for (const Binding &b : std::as_const(restored)) {
                if (b.id == id) {
                    clash = true;
                    break;
                }
            }
            if (!clash)
                break;
        }

        QString reason;
        if (!m_backend->registerHotkey(id, chord, &reason)) {
            failures << QStringLiteral("%1（%2）：%3")
                            .arg(actionName(kActions[static_cast<size_t>(i)]),
                                 chordToText(chord), failureDetail(reason));
            continue;
        }
        Binding binding;
        binding.id = id;
        binding.chord = chord;
        binding.action = kActions[static_cast<size_t>(i)];
        restored.append(binding);
    }
    m_bindings = restored;

    if (!failures.isEmpty()) {
        setError(error, QStringLiteral("恢复全局热键时部分注册失败：%1。请在设置中重新绑定这些热键。")
                            .arg(failures.join(QStringLiteral("；"))));
    }
}

std::optional<HotkeyAction> HotkeyRegistry::actionForId(int id) const
{
    for (const Binding &binding : m_bindings) {
        if (binding.id == id)
            return binding.action;
    }
    return std::nullopt;
}

bool HotkeyRegistry::hasBinding(HotkeyAction action) const
{
    return indexOfAction(action) >= 0;
}

HotkeyChord HotkeyRegistry::bindingFor(HotkeyAction action) const
{
    const int index = indexOfAction(action);
    return index >= 0 ? m_bindings.at(index).chord : HotkeyChord{};
}

} // namespace qtshot::hotkeys
