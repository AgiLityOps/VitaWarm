#ifndef VITAWARM_IMPOSE_H
#define VITAWARM_IMPOSE_H

#include <paf.h>
#include <stdint.h>

extern const uint32_t kVitawarmQuickMenuBoxId;
extern const char* const kVitawarmIdRow;

class VitawarmImpose {
   public:
    VitawarmImpose(paf::Plugin* plugin, paf::ui::Widget* impose_root, paf::ui::Widget* box);
    ~VitawarmImpose();

    VitawarmImpose(const VitawarmImpose&) = delete;
    VitawarmImpose& operator=(const VitawarmImpose&) = delete;

    bool failed() const { return failed_; }
    paf::ui::Widget* box() const { return box_; }

    /** Destroys the rows if their Quick Menu is still open, then deletes this object. */
    void remove();

    /** The object behind the rows on screen, or NULL. SceShell main thread only. */
    static VitawarmImpose* active();
    /** Button listeners that ScePaf has not deleted yet. */
    static int live_listeners();

    static void update(void* arg);
    static void on_toggle(int32_t type, paf::ui::Handler* self, paf::ui::Event* event, void* userdata);
    static void on_kelvin(int32_t type, paf::ui::Handler* self, paf::ui::Event* event, void* userdata);

   private:
    paf::ui::Widget* child(const char* name) const;
    paf::ui::Widget* create_separator() const;
    bool box_open() const;
    void destroy_widgets();
    void sync_checkbox();
    void sync_kelvin();

    paf::Plugin* plugin_ = NULL;
    paf::ui::Widget* impose_root_ = NULL;
    paf::ui::Widget* box_ = NULL;
    paf::ui::Widget* separator_ = NULL;
    paf::ui::Widget* mid_separator_ = NULL;
    paf::ui::Widget* bottom_separator_ = NULL;
    paf::ui::Widget* row_ = NULL;
    paf::ui::Widget* kelvin_row_ = NULL;
    paf::ui::Widget* title_ = NULL;
    paf::ui::Widget* toggle_ = NULL;
    paf::ui::Widget* temp_label_ = NULL;
    paf::ui::Widget* kelvin_value_ = NULL;
    paf::ui::Widget* kelvin_down_ = NULL;
    paf::ui::Widget* kelvin_up_ = NULL;
    bool failed_ = false;
};

#endif
