// Which expression the face of h4ck.face takes for a sentence.
#pragma once

#include "whole.h"

#include <set>
#include <string>

namespace h4ck
{

// -1 for bad news, such as "Two tests failed.", otherwise 0. A solved or absent problem is no bad news.
inline int moodOf(const std::string& text)
{
    static const std::set<std::string> bad = {
        "error", "errors", "failed", "fails", "failure", "crash", "crashed", "crashes", "broken", "problem", "problems", "unfortunately", "sorry", "wrong", "lost",
        "fehler", "fehlgeschlagen", "gescheitert", "abgestürzt", "absturz", "kaputt", "problem", "probleme", "leider", "falsch", "verloren", "scheitert"
    };
    static const std::set<std::string> good = {
        "no", "none", "zero", "without", "fixed", "solved", "resolved", "repaired", "gone", "passed", "works",
        "kein", "keine", "keinen", "null", "ohne", "behoben", "gelöst", "repariert", "weg", "bestanden", "läuft", "funktioniert"
    };
    int found = 0;
    for (const std::string& word : wordsOf(text))
    {
        if (good.count(word) != 0)
        {
            return 0;
        }
        found -= static_cast<int>(bad.count(word));
    }
    return found < 0 ? -1 : 0;
}

} // namespace h4ck
