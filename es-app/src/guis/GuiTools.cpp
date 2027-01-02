#include <string>
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <algorithm>
#include "AudioManager.h"
#include "VolumeControl.h"
#include "guis/GuiTools.h"
#include "components/MenuComponent.h"
#include "Window.h"
#include "utils/FileSystemUtil.h"
#include "utils/StringUtil.h"
#include "guis/arkos4clone/ArkOSUtil.h"

// ------------------- SubMenuWrapper -------------------
class SubMenuWrapper : public GuiComponent
{
public:
    SubMenuWrapper(Window* window, MenuComponent* menu)
        : GuiComponent(window), mMenu(menu)
    {
        addChild(menu);
    }

    void close()
    {
        mWindow->removeGui(this);
    }

    bool input(InputConfig* config, Input input) override
    {
        if (input.value != 0 && config->isMappedTo(BUTTON_BACK, input))
        {
            close();
            return true;
        }
        return GuiComponent::input(config, input);
    }

private:
    MenuComponent* mMenu;
};

static void centerToolsMenu(MenuComponent& menu)
{
    const auto size = menu.getSize();
    menu.setPosition(std::max(0.f, (Renderer::getScreenWidth() - size.x()) * 0.5f),
                     std::max(0.f, (Renderer::getScreenHeight() - size.y()) * 0.5f), 0.f);
}

// ------------------- GuiTools -------------------
GuiTools::GuiTools(Window* window)
    : GuiTools(window, "/opt/system", _("OPTIONS"))
{
}

GuiTools::GuiTools(Window* window, const std::string& rootPath, const std::string& title)
    : GuiComponent(window)
    , mMenu(window, title)
    , mResolver(new NameResolver(rootPath))
    , mRootPath(rootPath)
{
    addChild(&mMenu);

    addScriptsToMenu(mMenu, rootPath);

    mMenu.addButton(_("BACK"), "back", [this] { delete this; });

    centerToolsMenu(mMenu);
}

GuiTools::~GuiTools()
{
}

bool GuiTools::addScriptsToMenu(MenuComponent& menu, const std::string& folderPath)
{
    auto items = Utils::FileSystem::getDirContent(folderPath);
    std::vector<std::pair<std::string, SubMenuWrapper*> > folders;
    std::vector<std::pair<std::string, std::string> > scripts;

    for (auto& item : items)
    {
        std::string fileName = Utils::FileSystem::getFileName(item);

        if (Utils::FileSystem::isDirectory(item))
        {
            MenuComponent* subMenu = new MenuComponent(mWindow, fileName);
            bool hasItems = addScriptsToMenu(*subMenu, item);
            if (hasItems)
            {
                SubMenuWrapper* wrapper = new SubMenuWrapper(mWindow, subMenu);

                subMenu->addButton(_("BACK"), "back", [wrapper] {
                    wrapper->close();
                });

                centerToolsMenu(*subMenu);
                std::string resolved = mResolver->resolve(item);
                std::string displayName = _U("\uF07B ");
                displayName += _(resolved.c_str());
                folders.push_back(std::make_pair(displayName, wrapper));
            }
            else
            {
                delete subMenu;
            }
        }
        else if (Utils::String::toLower(Utils::FileSystem::getExtension(fileName)) == ".sh")
        {
            std::string resolved = mResolver->resolve(item);
            std::string displayName = _U("\uF013 ");
            displayName += _(resolved.c_str());
            scripts.push_back(std::make_pair(displayName, item));
        }
    }

    // Sort case-insensitive
    // Keep Netplay before Stop ZeroTier regardless of the localized labels.
    std::sort(folders.begin(), folders.end(),
        [](const std::pair<std::string, SubMenuWrapper*>& a,
           const std::pair<std::string, SubMenuWrapper*>& b) {
            return Utils::String::toLower(a.first) < Utils::String::toLower(b.first);
        });

    std::sort(scripts.begin(), scripts.end(),
        [](const std::pair<std::string, std::string>& a,
           const std::pair<std::string, std::string>& b) {
            return Utils::String::toLower(a.second) < Utils::String::toLower(b.second);
        });

    // Add folder entries - capture only the pointer, not the whole vector
    for (size_t i = 0; i < folders.size(); ++i)
    {
        SubMenuWrapper* wrapperPtr = folders[i].second;
        std::string entryName = folders[i].first;
        menu.addEntry(entryName, true, [this, wrapperPtr] {
            mWindow->pushGui(wrapperPtr);
        }, "");
    }

    // Add script entries - capture only the script path, not the whole vector
    for (size_t i = 0; i < scripts.size(); ++i)
    {
        std::string scriptPath = scripts[i].second;
        std::string entryName = scripts[i].first;
        menu.addEntry(entryName, false, [this, scriptPath] {
            launchTool(scriptPath);
        }, "");
    }

    return (!folders.empty() || !scripts.empty());
}

void GuiTools::launchTool(const std::string& script)
{
    AudioManager::getInstance()->deinit();
    VolumeControl::getInstance()->deinit();
    mWindow->deinit(true);

    // Netplay uses SDL directly. Keep stderr in the journal and leave tty1 alone.
    pid_t child = fork();
    if (child == 0)
    {
        execl("/bin/bash", "bash", script.c_str(), (char*)nullptr);
        _exit(127);
    }
    int status = 0;
    pid_t done = -1;
    if (child > 0)
        do { done = waitpid(child, &status, 0); } while (done < 0 && errno == EINTR);

    mWindow->init(true);
    VolumeControl::getInstance()->init();
    AudioManager::getInstance()->init();
    if (done < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        mWindow->displayNotificationMessage(_("ONLINE TOOL FAILED"));
}

bool GuiTools::input(InputConfig* config, Input input)
{
    if (input.value != 0 && config->isMappedTo(BUTTON_BACK, input))
    {
        GuiComponent* top = mWindow->peekGui();
        if (top != this)
        {
            mWindow->removeGui(top);
            return true;
        }
        else
        {
            delete this;
            return true;
        }
    }
    return GuiComponent::input(config, input);
}

void GuiTools::render(const Transform4x4f& parentTrans)
{
    GuiComponent::render(parentTrans);
}
