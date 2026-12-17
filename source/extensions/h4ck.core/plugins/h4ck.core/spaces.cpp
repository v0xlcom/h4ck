#include "state.h"

#include <carb/Framework.h>
#include <carb/dictionary/DictionaryUtils.h>
#include <carb/dictionary/IDictionary.h>
#include <carb/dictionary/ISerializer.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sys/stat.h>

namespace h4ck
{
namespace
{

std::string spacesPath()
{
    const char* home = std::getenv("HOME");
    const std::string root = home != nullptr && home[0] != '\0' ? home : "/tmp";
    const std::string dir = root + "/.local/share/h4ck";
    mkdir((root + "/.local").c_str(), 0755);
    mkdir((root + "/.local/share").c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    return dir + "/spaces.json";
}

void setDefault(Harness& state)
{
    const char* home = std::getenv("HOME");
    state.spaces.clear();
    state.spaces.push_back(Space{ "home", home != nullptr && home[0] != '\0' ? home : "/" });
    state.selected = "home";
}

const char* itemString(carb::dictionary::IDictionary* dict, const carb::dictionary::Item* root, const char* path)
{
    const carb::dictionary::Item* item = dict->getItem(root, path);
    if (item == nullptr)
    {
        return nullptr;
    }
    return dict->getStringBuffer(item);
}

} // namespace

bool saveSpacesFile()
{
    Harness& state = harness();
    auto* dict = carb::getCachedInterface<carb::dictionary::IDictionary>();
    auto* framework = carb::getFramework();
    if (dict == nullptr || framework == nullptr)
    {
        return false;
    }
    auto* serializer = framework->tryAcquireInterface<carb::dictionary::ISerializer>("carb.dictionary.serializer-json.plugin");
    if (serializer == nullptr)
    {
        return false;
    }
    carb::dictionary::Item* root = dict->createItem(nullptr, "", carb::dictionary::ItemType::eDictionary);
    dict->makeStringAtPath(root, "selected", state.selected.c_str());
    for (size_t i = 0; i < state.spaces.size(); ++i)
    {
        const std::string base = "spaces/" + std::to_string(i);
        dict->makeStringAtPath(root, (base + "/name").c_str(), state.spaces[i].name.c_str());
        dict->makeStringAtPath(root, (base + "/folder").c_str(), state.spaces[i].folder.c_str());
    }
    const char* text = serializer->createStringBufferFromDictionary(root, carb::dictionary::SerializerOptions(0));
    dict->destroyItem(root);
    if (text == nullptr)
    {
        return false;
    }
    const std::string path = spacesPath();
    const std::string tmp = path + ".tmp";
    FILE* file = std::fopen(tmp.c_str(), "w");
    bool ok = false;
    if (file != nullptr)
    {
        ok = std::fputs(text, file) >= 0 && std::fclose(file) == 0;
        if (ok)
        {
            ok = std::rename(tmp.c_str(), path.c_str()) == 0;
        }
    }
    serializer->destroyStringBuffer(text);
    return ok;
}

bool loadSpacesFile()
{
    Harness& state = harness();
    const std::string path = spacesPath();
    std::ifstream in(path);
    if (!in)
    {
        setDefault(state);
        return true;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto* dict = carb::getCachedInterface<carb::dictionary::IDictionary>();
    auto* framework = carb::getFramework();
    if (dict == nullptr || framework == nullptr)
    {
        setDefault(state);
        return false;
    }
    auto* serializer = framework->tryAcquireInterface<carb::dictionary::ISerializer>("carb.dictionary.serializer-json.plugin");
    if (serializer == nullptr)
    {
        setDefault(state);
        return false;
    }
    carb::dictionary::Item* root = serializer->createDictionaryFromStringBuffer(text.c_str(), text.size());
    if (root == nullptr)
    {
        setDefault(state);
        return false;
    }
    state.spaces.clear();
    for (int i = 0; i < 64; ++i)
    {
        const std::string base = "spaces/" + std::to_string(i);
        const char* name = itemString(dict, root, (base + "/name").c_str());
        const char* folder = itemString(dict, root, (base + "/folder").c_str());
        if (name == nullptr || folder == nullptr || name[0] == '\0')
        {
            break;
        }
        state.spaces.push_back(Space{ name, folder });
    }
    const char* selected = itemString(dict, root, "selected");
    state.selected = selected != nullptr ? selected : "";
    dict->destroyItem(root);
    if (state.spaces.empty())
    {
        setDefault(state);
    }
    if (state.selected.empty())
    {
        state.selected = state.spaces.front().name;
    }
    return true;
}

} // namespace h4ck
