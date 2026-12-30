// The layer a soldier's face has for itself. The engine shows 2 clips on top of a body: 1 is his face for as long as he
// lives, the other is for gestures and hits. A face is only ever replaced, never just ended, so there is no moment
// without one. A face that fades out under the next one sits on the other layer and leaves it to whoever asks.
#include "actuation_core.hpp"

#include <algorithm>

namespace npci
{
bool ActuationCore::wear_face(Handle npc, const std::string& sequence, double weight, double fade, double wait)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (lacks(npc).has(Mechanic::face))
        return refuse("a machine wears no expression");
    const ClipFacts* const facts = known_clip(npc, sequence);
    if ((facts ? facts->seconds : hands_.clip_seconds(npc, sequence)) <= 0)
        return refuse("his model has no clip " + sequence);
    // A face asked for while another still waits does not wait longer than that one would have.
    const double until = now_ + std::max(0.0, wait);
    row->face.wait_until = row->face.wanted.empty() ? until : std::min(row->face.wait_until, until);
    row->face.wanted = sequence;
    row->face.weight = std::clamp(weight, 0.0, 1.0);
    row->face.fade = std::max(0.0, fade);
    step_face(npc, *row, now_);
    return true;
}

std::string ActuationCore::worn_face(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->face.layer >= 0 && hands_.layer_plays(npc, row->face.layer, row->face.clip) ? row->face.clip
                                                                                                   : std::string();
}

void ActuationCore::make_room(Handle npc)
{
    SoldierHands* const row = find(npc);
    if (row && row->face.leaving >= 0 && hands_.free_layers(npc) <= 0)
    {
        hands_.drop_layer(npc, row->face.leaving, row->face.leaving_clip);
        row->face.leaving = -1;
    }
}

void ActuationCore::step_face(Handle npc, SoldierHands& row, double now)
{
    FaceLayer& face = row.face;
    if (face.leaving >= 0 && !hands_.layer_plays(npc, face.leaving, face.leaving_clip))
        face.leaving = -1;
    if (face.layer >= 0 && !hands_.layer_plays(npc, face.layer, face.clip))
    {
        // Whoever took it away, he does not stay without one.
        tell("actuation.face_lost", npc, face.clip);
        face.layer = -1;
        if (face.wanted.empty())
        {
            face.wanted = face.clip;
            face.fade = 0;
        }
    }
    if (face.wanted.empty())
        return;
    make_room(npc);
    double fade = face.fade;
    if (hands_.free_layers(npc) <= 0)
    {
        // Something else holds the other layer. The old face stays for as long as the new one can wait, then the new
        // one takes its place at once: fading in from nothing would show no face.
        if (face.layer < 0 || now < face.wait_until || !hands_.drop_layer(npc, face.layer, face.clip))
            return;
        face.layer = -1;
        fade = 0;
    }
    const int layer = hands_.play_layer(npc, face.wanted, face.weight, fade, true);
    if (layer < 0)
        return;
    if (face.layer >= 0 && hands_.stop_layer(npc, face.layer, face.clip, fade))
    {
        face.leaving = face.layer;
        face.leaving_clip = face.clip;
    }
    face.layer = layer;
    face.clip = std::move(face.wanted);
    face.wanted.clear();
}
} // namespace npci
