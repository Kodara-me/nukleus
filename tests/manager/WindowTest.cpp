#include "Check.h"
#include "TestDaemon.h"

#include "manager-install-dialog.h"
#include "manager-json.h"
#include "manager-widgets.h"
#include "manager-window.h"
#include "memory-keys.h"

#include <boost/asio/ip/udp.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>

// The manager's window against a real nukleusd with fake tools. The keyring is in memory.
using namespace nukleus;
using namespace nukleus::test;

namespace
{
bool iterateUntil(const std::function<bool()> &done, int seconds = 20)
{
    for (const auto end = g_get_monotonic_time() + seconds * G_USEC_PER_SEC; g_get_monotonic_time() < end;) {
        if (done()) return true;
        if (!g_main_context_iteration(nullptr, FALSE)) g_usleep(1000);
    }
    return done();
}

void iterateFor(int milliseconds)
{
    const auto end = g_get_monotonic_time() + milliseconds * 1000;
    iterateUntil([end] { return g_get_monotonic_time() >= end; });
}

GtkWidget *findWidget(GtkWidget *root, const std::function<bool(GtkWidget *)> &wanted)
{
    if (!root || wanted(root)) return root;
    for (auto *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (auto *found = findWidget(child, wanted)) return found;
    return nullptr;
}

GtkWidget *named(GtkWidget *root, const std::string &name)
{
    return findWidget(root, [&](GtkWidget *widget) { return name == gtk_widget_get_name(widget); });
}

std::string withoutMnemonic(const char *label)
{
    std::string text = label ? label : "";
    std::erase(text, '_');
    return text;
}

GtkWidget *button(GtkWidget *root, const std::string &label)
{
    return findWidget(root, [&](GtkWidget *widget) { return GTK_IS_BUTTON(widget) && withoutMnemonic(gtk_button_get_label(GTK_BUTTON(widget))) == label; });
}

AdwNavigationSplitView *split(GtkWidget *window)
{
    return ADW_NAVIGATION_SPLIT_VIEW(findWidget(window, [](GtkWidget *widget) { return ADW_IS_NAVIGATION_SPLIT_VIEW(widget); }));
}

void click(GtkWidget *widget) { g_signal_emit_by_name(widget, "clicked"); }

void type(GtkWidget *row, const std::string &text) { gtk_editable_set_text(GTK_EDITABLE(row), text.c_str()); }

std::string typed(GtkWidget *row) { return gtk_editable_get_text(GTK_EDITABLE(row)); }

std::optional<std::string> networkAddress()
{
    // Chooses a route without sending anything.
    boost::asio::io_context context;
    boost::asio::ip::udp::socket socket(context, boost::asio::ip::udp::v4());
    boost::system::error_code error;
    socket.connect({boost::asio::ip::make_address("192.0.2.1"), 9}, error);
    if (error) return std::nullopt;
    return socket.local_endpoint().address().to_string();
}

struct App
{
    TestDaemon daemon;
    files::TemporaryDirectory configuration;
    MemoryKeys *keys = memory_keys_new();
    ManagerClient *client = nullptr;
    ManagerConnection *connection = nullptr;
    ManagerSettings *settings = nullptr;
    GtkWidget *window = nullptr;
    bool destroyed = false;

    App()
    {
        daemon.addModel("flux.safetensors");
        daemon.addModel("sdxl.safetensors");
        daemon.addModel("llm/chat.gguf");
        daemon.addModel("companion/vae.safetensors");
        daemon.addModel("companion/t5.gguf");
        daemon.addModel("companion/mm.gguf");
        daemon.addModel("animation/wan.gguf");
        daemon.addModel("animation/companions/wan.gguf/high-noise/high.gguf");
        daemon.describe("", {{"flux.safetensors", {{"displayName", "Flux"}, {"modelType", "diffusion"}}}, {"sdxl.safetensors", {{"displayName", "SDXL"}}}});
        daemon.describe("llm", {{"chat.gguf", {{"displayName", "Chat"}, {"recommendedOptions", defaultOptions()}}}});
        daemon.describe("companion", {{"vae.safetensors", {{"displayName", "VAE"}, {"recommendedOptions", {{"subtype", "vae"}}}}},
                                      {"t5.gguf", {{"displayName", "T5"}, {"recommendedOptions", {{"subtype", "t5xxl"}}}}},
                                      {"mm.gguf", {{"displayName", "Projector"}, {"recommendedOptions", {{"subtype", "mmproj"}}}}}});
        daemon.describe("animation", {{"wan.gguf", {{"displayName", "Wan"},
            {"companionFiles", {{"high-noise", "companions/wan.gguf/high-noise/high.gguf"}, {"lora-low-noise", "companions/wan.gguf/lora/low.safetensors"}}},
            {"recommendedOptions", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:t5.gguf"}, {"fps", 16}}}}}});
    }
    ~App()
    {
        close();
        g_object_unref(keys);
    }

    static Json defaultOptions() { return {{"temperature", 0.8}, {"topP", 0.95}, {"contextLength", 4096}, {"maxTokens", 1024}}; }

    void open(std::uint16_t port)
    {
        client = manager_client_new();
        manager_client_set_port(client, port, 100);
        settings = manager_settings_new(configuration.path().string().c_str());
        connection = manager_connection_new(client, settings, MANAGER_KEYS(keys));
        window = GTK_WIDGET(manager_window_new(nullptr, client, connection, settings));
        destroyed = false;
        g_signal_connect(window, "destroy", G_CALLBACK(+[](GtkWidget *, bool *flag) { *flag = true; }), &destroyed);
        gtk_window_present(GTK_WINDOW(window));
        manager_connection_start(connection);
    }
    void start()
    {
        daemon.start();
        open(daemon.port());
        CHECK(iterateUntil([this] { return manager_client_has_models(client) && manager_client_get_routing(client); }));
    }
    void close()
    {
        if (!client) return;
        if (!destroyed) gtk_window_destroy(GTK_WINDOW(window));
        iterateFor(20);
        g_clear_object(&connection);
        g_clear_object(&settings);
        g_clear_object(&client);
    }

    AdwDialog *dialog() const { return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window)); }
    GtkWidget *content() const { return dialog() ? GTK_WIDGET(dialog()) : window; }
    // For an installation, stops waiting when it fails, and says why.
    bool waitForNoDialog() const
    {
        const auto failed = [this] { return manager_client_get_install(client)->state == MANAGER_INSTALL_FAILED; };
        iterateUntil([&] { return dialog() == nullptr || failed(); });
        if (dialog() && failed()) std::cerr << manager_client_get_install(client)->message << '\n';
        return dialog() == nullptr;
    }
    // The alert opened over the window or over its dialog.
    GtkWidget *alert() const
    {
        GtkWidget *found = nullptr;
        iterateUntil([&] {
            found = findWidget(window, [](GtkWidget *widget) { return ADW_IS_ALERT_DIALOG(widget); });
            return found != nullptr;
        }, 5);
        return found;
    }
    void answer(const std::string &label) const
    {
        auto *shown = alert();
        CHECK(shown);
        auto *choice = shown ? button(shown, label) : nullptr;
        CHECK(choice);
        if (choice) click(choice);
        iterateUntil([this] { return !findWidget(window, [](GtkWidget *widget) { return ADW_IS_ALERT_DIALOG(widget); }); });
        iterateFor(50); // The answer is acted on after the dialog has left.
    }
    void chooseCategory(const std::string &category) const
    {
        auto *shown = field("category");
        g_object_ref(shown); // Its address is not given to the new row.
        manager_choice_row_choose(MANAGER_CHOICE_ROW(shown), category.c_str());
        // The dialog makes its fields again, the category included.
        CHECK(iterateUntil([&] { auto *now = named(content(), "category"); return now && now != shown; }));
        g_object_unref(shown);
    }
    void act(const char *action) const { gtk_widget_activate_action(window, action, nullptr); }
    bool can(const char *action) const
    {
        return g_action_get_enabled(g_action_map_lookup_action(G_ACTION_MAP(window), action));
    }
    AdwSidebar *sidebar() const { return ADW_SIDEBAR(findWidget(window, [](GtkWidget *widget) { return ADW_IS_SIDEBAR(widget); })); }
    AdwSidebarItem *item(const std::string &id) const
    {
        AdwSidebarItem *found = nullptr;
        for (guint i = 0; (found = adw_sidebar_get_item(sidebar(), i)); ++i)
            if (id == static_cast<const char *>(g_object_get_data(G_OBJECT(found), "id"))) break;
        return found;
    }
    std::string sectionOf(const std::string &id) const
    {
        auto *found = item(id);
        return found ? adw_sidebar_section_get_title(adw_sidebar_item_get_section(found)) : "";
    }
    void select(const std::string &id) const
    {
        auto *wanted = item(id);
        CHECK(wanted);
        if (wanted) adw_sidebar_set_selected(sidebar(), adw_sidebar_item_get_index(wanted));
        iterateFor(20);
    }
    GtkWidget *field(const std::string &name) const
    {
        auto *found = named(content(), name);
        if (!found) check(false, ("there is a field " + name).c_str(), __FILE__, __LINE__);
        return found;
    }
    Json model(const std::string &id) const
    {
        auto *found = manager_client_find_model(client, id.c_str());
        if (!found) return {};
        char *text = manager_json_print(found);
        auto value = Json::parse(text);
        g_free(text);
        return value;
    }
    Json options(const std::string &id) const { return model(id).value("recommendedOptions", Json::object()); }
    std::string shownTitle() const
    {
        auto *page = findWidget(window, [](GtkWidget *widget) {
            return ADW_IS_NAVIGATION_PAGE(widget) && g_strcmp0(adw_navigation_page_get_tag(ADW_NAVIGATION_PAGE(widget)), "model") == 0;
        });
        return page ? adw_navigation_page_get_title(ADW_NAVIGATION_PAGE(page)) : "";
    }
    std::string source(const std::string &name, std::uintmax_t size = 0) const
    {
        const auto path = daemon.root() / name;
        files::write(path, "new weights");
        if (size) std::filesystem::resize_file(path.string(), size);
        return path.string();
    }

    // Keeps a picture of the window when NUKLEUS_SCREENSHOTS names a directory, to look at the result.
    void picture(const std::string &name) const
    {
        const auto *directory = std::getenv("NUKLEUS_SCREENSHOTS");
        if (!directory) return;
        iterateFor(600);
        const int width = gtk_widget_get_width(window), height = gtk_widget_get_height(window);
        auto *paintable = gtk_widget_paintable_new(window);
        auto *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, snapshot, width, height);
        if (auto *node = gtk_snapshot_free_to_node(snapshot)) {
            auto *texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, nullptr);
            gdk_texture_save_to_png(texture, (std::string(directory) + "/" + name + ".png").c_str());
            g_object_unref(texture);
            gsk_render_node_unref(node);
        }
        g_object_unref(paintable);
    }
};
} // namespace

TEST(models_are_browsed_by_category_R12)
{
    App app;
    app.start();
    for (const auto *id : {"llm-chat:chat.gguf", "image-generation:flux.safetensors", "animation:wan.gguf", "companion:vae.safetensors"}) CHECK(app.item(id));
    CHECK_EQUAL(app.sectionOf("image-generation:flux.safetensors"), "Image Generation");
    CHECK_EQUAL(app.sectionOf("companion:t5.gguf"), "Text Encoders");
    CHECK_EQUAL(std::string(adw_sidebar_item_get_subtitle(app.item("animation:wan.gguf"))).substr(0, 9), "Missing: ");
    CHECK(app.can("add") && app.can("presets"));
    app.picture("1-start");
    app.select("image-generation:flux.safetensors");
    CHECK_EQUAL(app.shownTitle(), "Flux");
    CHECK(app.can("delete") && app.can("files"));
    // The service has no options for it yet: the suggested ones can be saved as they are.
    CHECK(app.can("save"));
    app.picture("2-image");
    app.select("animation:wan.gguf");
    CHECK(findWidget(app.window, [](GtkWidget *widget) {
        return ADW_IS_ACTION_ROW(widget) && g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(widget)), "Missing: low.safetensors") == 0;
    }));
    CHECK(!app.can("save"));
    app.picture("3-animation");
    app.select("companion:vae.safetensors");
    CHECK(!named(app.window, "explicitContent"));
    CHECK(app.field("subtype"));
}

TEST(options_are_edited_and_saved_R12)
{
    App app;
    app.start();
    app.select("image-generation:sdxl.safetensors");
    type(app.field("displayName"), " Photos ");
    adw_spin_row_set_value(ADW_SPIN_ROW(app.field("steps")), 33);
    adw_spin_row_set_value(ADW_SPIN_ROW(app.field("cfgScale")), 5.5);
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("sampler")), "euler_a");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("resolution")), "768");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("vaeModelId")), "companion:vae.safetensors");
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("explicitContent")), TRUE);
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("canEdit")), FALSE);
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("canGenerate")), FALSE);
    CHECK(!app.can("save"));
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("canGenerate")), TRUE);
    CHECK(app.can("save"));
    app.act("win.save");
    CHECK(iterateUntil([&] { return app.model("image-generation:sdxl.safetensors").value("displayName", "") == "Photos"; }));
    const auto model = app.model("image-generation:sdxl.safetensors");
    CHECK_EQUAL(model["recommendedOptions"].dump(), Json({{"width", 768}, {"height", 768}, {"steps", 33}, {"cfgScale", 5.5}, {"sampler", "euler_a"},
        {"scheduler", ""}, {"canEdit", false}, {"canGenerate", true}, {"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", ""},
        {"promptFormat", "phrases"}}).dump());
    CHECK(model["explicitContent"] == true);
    CHECK(!app.can("save"));
    CHECK_EQUAL(app.shownTitle(), "Photos");

    app.select("llm-chat:chat.gguf");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("mmprojModelId")), "companion:mm.gguf");
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("canBeTextEncoder")), TRUE);
    adw_spin_row_set_value(ADW_SPIN_ROW(app.field("maxTokens")), 5000);
    CHECK(!app.can("save"));
    app.picture("4-invalid");
    adw_spin_row_set_value(ADW_SPIN_ROW(app.field("maxTokens")), 512);
    app.act("win.save");
    CHECK(iterateUntil([&] { return app.model("llm-chat:chat.gguf").value("mmprojModelId", "") == "companion:mm.gguf"; }));
    CHECK_EQUAL(app.options("llm-chat:chat.gguf")["maxTokens"].dump(), "512");
}

TEST(animation_defaults_are_set_and_cleared_R12)
{
    App app;
    app.start();
    app.select("animation:wan.gguf");
    CHECK_EQUAL(typed(app.field("fps")), "16");
    type(app.field("fps"), "");
    type(app.field("cfgScale"), "3.5");
    type(app.field("skipLayers"), "7, 8,9");
    type(app.field("highNoise"), "0.8");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("offloadToCpu")), "false");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("container")), "mp4");
    type(app.field("width"), "830");
    CHECK(gtk_widget_has_css_class(app.field("width"), "error"));
    CHECK(!app.can("save"));
    type(app.field("width"), "832");
    CHECK(!gtk_widget_has_css_class(app.field("width"), "error"));
    app.act("win.save");
    const Json expected{{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:t5.gguf"}, {"cfgScale", 3.5},
        {"skipLayers", {7, 8, 9}}, {"loraWeights", {{"highNoise", 0.8}}}, {"offloadToCpu", false}, {"container", "mp4"}, {"width", 832}};
    CHECK(iterateUntil([&] { return app.options("animation:wan.gguf") == expected; }));
    CHECK_EQUAL(app.options("animation:wan.gguf").dump(), expected.dump());
}

TEST(unsaved_changes_are_never_lost_silently_R13)
{
    App app;
    app.start();
    const std::string sdxl = "image-generation:sdxl.safetensors", chat = "llm-chat:chat.gguf";
    app.select(chat);
    type(app.field("displayName"), "Changed");
    // Stay.
    app.select(sdxl);
    app.picture("5-unsaved");
    app.answer("Cancel");
    CHECK_EQUAL(app.shownTitle(), "Chat");
    CHECK_EQUAL(typed(app.field("displayName")), "Changed");
    CHECK(adw_sidebar_get_selected_item(app.sidebar()) == app.item(chat));
    // Discard.
    app.select(sdxl);
    app.answer("Discard");
    CHECK_EQUAL(app.shownTitle(), "SDXL");
    CHECK_EQUAL(app.model(chat)["displayName"].get<std::string>(), "Chat");
    // Save, then go on.
    app.select(chat);
    CHECK_EQUAL(typed(app.field("displayName")), "Chat");
    type(app.field("displayName"), "Changed");
    app.select(sdxl);
    app.answer("Save");
    CHECK(iterateUntil([&] { return app.shownTitle() == "SDXL"; }));
    CHECK(iterateUntil([&] { return app.model(chat).value("displayName", "") == "Changed"; }));
    // Closing the window asks too.
    type(app.field("displayName"), "Other");
    gtk_window_close(GTK_WINDOW(app.window));
    app.answer("Cancel");
    iterateFor(50);
    CHECK(!app.destroyed);
    gtk_window_close(GTK_WINDOW(app.window));
    app.answer("Discard");
    CHECK(iterateUntil([&] { return app.destroyed; }));
}

TEST(models_are_installed_from_local_files_R12)
{
    App app;
    app.start();
    app.act("win.add");
    CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
    app.chooseCategory("animation");
    app.picture("6-add");
    auto *start = app.field("start");
    CHECK(!gtk_widget_get_sensitive(start));
    type(app.field("source"), app.source("wan-low.gguf"));
    type(app.field("high-noise"), app.source("wan-high.gguf"));
    type(app.field("displayName"), "New Wan");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("vaeModelId")), "new");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("textEncoderModelId")), "companion:t5.gguf");
    CHECK(!gtk_widget_get_sensitive(start));
    type(app.field("newVae"), app.source("wan vae.safetensors"));
    CHECK(gtk_widget_get_sensitive(start));
    click(start);
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return app.shownTitle() == "New Wan"; }));
    const auto model = app.model("animation:wan-low.gguf");
    CHECK_EQUAL(model.value("modelType", ""), "diffusion");
    CHECK(model["companionFiles"].contains("high-noise"));
    CHECK_EQUAL(app.options("animation:wan-low.gguf").value("vaeModelId", ""), "companion:wan vae.safetensors");
    CHECK_EQUAL(app.model("companion:wan vae.safetensors").value("displayName", ""), "wan vae");
    CHECK_EQUAL(files::read(app.daemon.models() / "animation/wan-low.gguf").value_or(""), "new weights");
}

TEST(a_failed_installation_can_be_tried_again_R12)
{
    App app;
    app.start();
    app.act("win.add");
    app.chooseCategory("upscaler");
    CHECK(!named(app.content(), "explicitContent"));
    // Nothing listens there.
    type(app.field("source"), "https://127.0.0.1:1/upscale.gguf");
    type(app.field("displayName"), "Upscaler");
    click(app.field("start"));
    CHECK(iterateUntil([&] { return manager_client_get_install(app.client)->state == MANAGER_INSTALL_FAILED; }));
    CHECK(app.dialog());
    CHECK_EQUAL(typed(app.field("displayName")), "Upscaler");
    type(app.field("source"), app.source("upscale.gguf"));
    click(app.field("start"));
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return app.shownTitle() == "Upscaler"; }));
}

TEST(closing_the_dialog_cancels_the_installation_R12)
{
    App app;
    app.start();
    app.act("win.add");
    app.chooseCategory("upscaler");
    type(app.field("source"), app.source("large.gguf", std::uintmax_t(4) << 30));
    type(app.field("displayName"), "Large");
    click(app.field("start"));
    CHECK(iterateUntil([&] { return manager_client_get_install(app.client)->state == MANAGER_INSTALL_DOWNLOADING; }));
    adw_dialog_close(app.dialog());
    CHECK(app.waitForNoDialog());
    CHECK_EQUAL(int(manager_client_get_install(app.client)->state), int(MANAGER_INSTALL_CANCELED));
    CHECK(!files::exists(app.daemon.models() / "upscaler/large.gguf"));
}

TEST(optional_files_are_attached_and_removed_R12)
{
    App app;
    app.start();
    app.select("animation:wan.gguf");
    app.act("win.files");
    CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
    app.picture("7-files");
    CHECK(!named(app.content(), "high-noise"));
    click(app.field("remove-high-noise"));
    app.answer("Remove");
    CHECK(iterateUntil([&] { return !app.model("animation:wan.gguf")["companionFiles"].contains("high-noise"); }));
    CHECK(iterateUntil([&] { return named(app.content(), "high-noise") != nullptr; }));
    type(app.field("high-noise"), app.source("other-high.gguf"));
    type(app.field("lora-low-noise"), app.source("low.safetensors"));
    click(app.field("start"));
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return app.model("animation:wan.gguf")["companionFiles"].contains("high-noise"); }));
    CHECK(app.model("animation:wan.gguf").value("missingFiles", Json::array()).empty());
    CHECK_EQUAL(app.shownTitle(), "Wan");
}

TEST(models_are_deleted_after_a_confirmation_R12)
{
    App app;
    app.start();
    app.select("image-generation:flux.safetensors");
    app.act("win.delete");
    app.answer("Cancel");
    CHECK(app.item("image-generation:flux.safetensors"));
    app.act("win.delete");
    app.answer("Delete");
    CHECK(iterateUntil([&] { return !app.item("image-generation:flux.safetensors"); }));
    CHECK(!files::exists(app.daemon.models() / "flux.safetensors"));
    CHECK(app.shownTitle() != "Flux");
}

TEST(presets_are_edited_R12)
{
    App app;
    app.start();
    app.act("win.presets");
    CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
    app.picture("8-presets");
    click(app.field("addPreset"));
    iterateFor(400);
    type(app.field("name"), "Portraits");
    CHECK_EQUAL(typed(app.field("nameFr")), "Nouveau préréglage");
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("modelId")), "image-generation:sdxl.safetensors");
    CHECK_EQUAL(adw_spin_row_get_value(ADW_SPIN_ROW(app.field("steps"))), 28.0);
    adw_spin_row_set_value(ADW_SPIN_ROW(app.field("steps")), 12);
    manager_choice_row_choose(MANAGER_CHOICE_ROW(app.field("identityViews")), "4");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.field("positivePrefix"))), "one\ntwo", -1);
    app.picture("9-preset");
    // Leaving asks first.
    adw_dialog_close(app.dialog());
    app.answer("Cancel");
    CHECK(app.dialog());
    click(app.field("savePresets"));
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return json_array_get_length(manager_json_array(manager_client_get_routing(app.client), "presets")) == 3; }));
    char *text = manager_json_print(manager_client_get_routing(app.client));
    auto preset = Json::parse(text)["presets"][2];
    g_free(text);
    CHECK(preset["id"].get<std::string>().starts_with("preset-"));
    preset.erase("id");
    CHECK_EQUAL(preset.dump(), Json({{"name", "Portraits"}, {"nameFr", "Nouveau préréglage"}, {"modelId", "image-generation:sdxl.safetensors"}, {"steps", 12},
        {"cfgScale", 7}, {"identityViews", 4}, {"positivePrefix", "one\ntwo"}, {"negativePrefix", ""}}).dump());

    app.act("win.presets");
    iterateUntil([&] { return app.dialog() != nullptr; });
    g_signal_emit_by_name(app.field("edit-high"), "activated");
    iterateFor(400);
    adw_switch_row_set_active(ADW_SWITCH_ROW(app.field("default")), TRUE);
    click(app.field("savePresets"));
    CHECK(app.waitForNoDialog());
    text = manager_json_print(manager_client_get_routing(app.client));
    const auto qualities = Json::parse(text)["editingQualities"];
    g_free(text);
    CHECK(qualities[2]["default"] == true && qualities[1]["default"] == false && qualities[0]["default"] == false);
}

TEST(the_window_waits_for_the_service_R14)
{
    App app;
    app.start();
    const auto port = app.daemon.port();
    app.select("llm-chat:chat.gguf");
    type(app.field("displayName"), "Kept");
    CHECK(app.daemon.stop());
    CHECK(iterateUntil([&] { return !manager_client_is_connected(app.client); }));
    CHECK(std::string(manager_client_get_problem(app.client)) != "");
    CHECK(!app.can("save") && !app.can("add"));
    iterateFor(400);
    app.picture("10-offline");
    // The main loop never waits for the service.
    const auto before = g_get_monotonic_time();
    iterateFor(300);
    CHECK(g_get_monotonic_time() - before < G_USEC_PER_SEC);
    app.daemon.start(port);
    CHECK(iterateUntil([&] { return app.can("save"); }));
    CHECK_EQUAL(typed(app.field("displayName")), "Kept");
    CHECK_EQUAL(std::string(manager_client_get_problem(app.client)), "");
}

TEST(everything_fits_in_360_pixels_R15)
{
    App app;
    auto *settings = manager_settings_new(app.configuration.path().string().c_str());
    manager_settings_set_window(settings, 360, 640, FALSE);
    g_object_unref(settings);
    app.start();
    // Without a compositor, the borders are taken from the size.
    const auto narrow = [&] { return gtk_widget_get_width(app.window) <= 360; };
    CHECK(narrow());
    CHECK(adw_sidebar_get_mode(app.sidebar()) == ADW_SIDEBAR_MODE_PAGE);
    app.picture("11-narrow-list");
    for (const auto *id : {"image-generation:sdxl.safetensors", "llm-chat:chat.gguf", "companion:vae.safetensors", "animation:wan.gguf"}) {
        app.select(id);
        g_signal_emit_by_name(app.sidebar(), "activated", adw_sidebar_item_get_index(app.item(id)));
        iterateFor(300);
        CHECK(adw_navigation_split_view_get_show_content(split(app.window)));
        CHECK(narrow());
    }
    app.picture("12-narrow-model");
    CHECK(app.daemon.stop());
    CHECK(iterateUntil([&] { return !manager_client_is_connected(app.client); }));
    adw_navigation_split_view_set_show_content(split(app.window), FALSE);
    iterateFor(300);
    app.picture("13-narrow-offline");
    CHECK(findWidget(GTK_WIDGET(adw_navigation_split_view_get_sidebar(split(app.window))), [](GtkWidget *widget) {
        return ADW_IS_BANNER(widget) && adw_banner_get_revealed(ADW_BANNER(widget));
    }));
    app.daemon.start(app.daemon.port());
    CHECK(iterateUntil([&] { return app.can("add") && app.can("presets"); }));
    for (const auto *action : {"win.add", "win.files", "win.presets", "win.connection"}) {
        app.act(action);
        CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
        iterateFor(300);
        CHECK(narrow());
        if (action == std::string("win.add")) app.picture("15-narrow-add");
        adw_dialog_force_close(app.dialog());
        CHECK(app.waitForNoDialog());
    }
    int minimum = 0;
    gtk_widget_measure(app.window, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, nullptr, nullptr, nullptr);
    CHECK(minimum <= 360);
}

TEST(the_key_goes_to_the_keyring_only_R21)
{
    const auto address = networkAddress();
    if (!address) return; // Nothing to check on a machine without a network.
    App app;
    files::write(app.daemon.root() / "token", "secret");
    app.daemon.arguments = {"--listen", *address, "--token-file", (app.daemon.root() / "token").string()};
    app.daemon.start();
    // What version 0.6.0 left behind.
    const auto old = app.configuration.path() / "Nukleus/Nukleus Manager.conf";
    std::filesystem::create_directories(old.parent_path().string());
    files::write(old, "[Service]\nHost=" + *address + "\nToken=secret\n");
    app.open(app.daemon.port());
    CHECK(iterateUntil([&] { return memory_keys_get(app.keys, address->c_str()) != nullptr; }));
    CHECK_EQUAL(std::string(memory_keys_get(app.keys, address->c_str())), "secret");
    CHECK(iterateUntil([&] { return manager_settings_get_key_saved(app.settings) != FALSE; }));
    CHECK_EQUAL(files::read(old).value(), "[Service]\nHost=" + *address + "\n");
    app.close();
    for (const auto &entry : std::filesystem::recursive_directory_iterator(app.configuration.path().string()))
        if (entry.is_regular_file()) CHECK(files::read(entry.path().string()).value().find("secret") == std::string::npos);
    // The next launch takes it from the keyring.
    app.open(app.daemon.port());
    CHECK(iterateUntil([&] { return manager_client_has_models(app.client); }));
    CHECK(!app.dialog());
}

TEST(a_locked_keyring_leaves_the_key_for_the_session_R22)
{
    const auto address = networkAddress();
    if (!address) return;
    App app;
    files::write(app.daemon.root() / "token", "secret");
    app.daemon.arguments = {"--listen", *address, "--token-file", (app.daemon.root() / "token").string()};
    memory_keys_set(app.keys, address->c_str(), "secret");
    memory_keys_set_locked(app.keys, TRUE);
    {
        auto *settings = manager_settings_new(app.configuration.path().string().c_str());
        manager_settings_set_connection(settings, address->c_str(), TRUE);
        g_object_unref(settings);
    }
    app.daemon.start();
    app.open(app.daemon.port());
    // The service refuses a connection without its key: the window asks for it.
    CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
    CHECK_EQUAL(typed(app.field("host")), *address);
    app.picture("14-connection");
    type(app.field("key"), "wrong");
    click(app.field("connect"));
    CHECK(iterateUntil([&] { return gtk_widget_get_sensitive(app.field("connect")) != FALSE; }));
    CHECK(app.dialog() && !manager_client_is_connected(app.client));
    type(app.field("key"), "secret");
    click(app.field("connect"));
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return manager_client_has_models(app.client); }));
    iterateFor(50);
    app.close();
    for (const auto &entry : std::filesystem::recursive_directory_iterator(app.configuration.path().string()))
        if (entry.is_regular_file()) CHECK(files::read(entry.path().string()).value().find("secret") == std::string::npos);
}

TEST(giving_up_a_connection_changes_nothing_R12)
{
    App app;
    app.start();
    app.act("win.connection");
    CHECK(iterateUntil([&] { return app.dialog() != nullptr; }));
    CHECK(manager_client_is_connected(app.client));
    for (const auto *host : {"ws://127.0.0.1", "example.test", ""}) {
        type(app.field("host"), host);
        CHECK(!gtk_widget_get_sensitive(app.field("connect")));
    }
    // Nothing answers at this address of the loopback network on another port than the service's own interface.
    type(app.field("host"), "127.0.0.99");
    click(app.field("connect"));
    CHECK(iterateUntil([&] { return gtk_widget_get_sensitive(app.field("connect")) != FALSE; }));
    CHECK(!manager_client_is_connected(app.client));
    adw_dialog_close(app.dialog());
    CHECK(app.waitForNoDialog());
    CHECK(iterateUntil([&] { return manager_client_has_models(app.client); }));
    CHECK_EQUAL(std::string(manager_client_get_host(app.client)), "127.0.0.1");
    CHECK_EQUAL(std::string(manager_settings_get_host(app.settings)), "127.0.0.1");
}

int main(int argc, char **argv)
{
    // A warning of GTK or GLib is a defect of the window.
    g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
    adw_init();
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, nullptr);
    return argc == 3 ? runUnitTests(std::strtoul(argv[1], nullptr, 10), std::strtoul(argv[2], nullptr, 10)) : runUnitTests();
}
