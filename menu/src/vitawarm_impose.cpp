#include "vitawarm_impose.h"

#include "vitawarm_kernel.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <stddef.h>

const uint32_t kVitawarmQuickMenuBoxId = 0x0EE0C8AFU;
const char* const kVitawarmIdRow = "vitawarm_row";

namespace {

const uint32_t kSeparatorNameId = 0x7AC075F7U;
const uint32_t kNetworkSeparatorNameId = 0xB97D057CU;
const uint32_t kSeparatorStyleId = 0x26C7781EU;
const float kSeparatorWidth = 835.0F;
const float kSeparatorHeight = 20.0F;

const char* const kTemplateId = "vitawarm_template";
const char* const kIdTitle = "vitawarm_title";
const char* const kIdToggle = "vitawarm_toggle";
const char* const kIdKelvinRow = "vitawarm_kelvin_row";
const char* const kIdTempLabel = "vitawarm_temp_label";
const char* const kIdKelvinValue = "vitawarm_kelvin_value";
const char* const kIdKelvinDown = "vitawarm_kelvin_down";
const char* const kIdKelvinUp = "vitawarm_kelvin_up";
const char* const kPsvsTitleGroupId = "psvs_group_impose_title";

const char* const kLogDir = "ux0:data/VitaWarm";
const char* const kLogPath = "ux0:data/VitaWarm/vitawarm_menu_v1.3.txt";

int log_dir_exists(void) {
    SceIoStat st;
    if (sceIoGetstat(kLogDir, &st) < 0) {
        return 0;
    }
    return SCE_S_ISDIR(st.st_mode) ? 1 : 0;
}

void append_log(const char* line) {
    unsigned n = 0;
    SceUID fd;

    if (line == NULL || !log_dir_exists()) {
        return;
    }
    while (line[n]) {
        n++;
    }

    fd = sceIoOpen(kLogPath, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) {
        return;
    }
    sceIoWrite(fd, line, n);
    sceIoClose(fd);
}

void log_syscall(const char* tag, int value) {
    char line[48];
    static const char hex[] = "0123456789ABCDEF";
    unsigned v = (unsigned)value;
    unsigned i = 0;
    unsigned p = 0;

    if (tag == NULL) {
        return;
    }
    while (tag[i] && p + 1u < sizeof(line)) {
        line[p++] = tag[i++];
    }
    if (p + 12u >= sizeof(line)) {
        return;
    }
    line[p++] = ' ';
    line[p++] = '0';
    line[p++] = 'x';
    for (i = 0; i < 8u; i++) {
        line[p++] = hex[(v >> (28u - 4u * i)) & 0xFu];
    }
    line[p++] = '\n';
    line[p] = 0;
    append_log(line);
}

void format_kelvin(int kelvin, wchar_t* out, unsigned cap) {
    wchar_t digits[8];
    unsigned n = 0;
    unsigned i;
    int v = kelvin;

    if (out == NULL || cap < 3u) {
        return;
    }
    if (v < 0) {
        v = 0;
    }
    do {
        digits[n++] = (wchar_t)(L'0' + (v % 10));
        v /= 10;
    } while (v > 0 && n < 7u);

    i = 0;
    while (n > 0 && i + 2u < cap) {
        out[i++] = digits[--n];
    }
    if (i + 2u <= cap) {
        out[i++] = L'K';
    }
    out[i] = 0;
}

float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

void kelvin_color(int kelvin, float* r, float* g, float* b) {
    const int k0 = 1500;
    const int k1 = 2700;
    const int k2 = 4500;
    const int k3 = 6300;
    float t;

    if (kelvin <= k0) {
        *r = 1.0F;
        *g = 0.52F;
        *b = 0.18F;
        return;
    }
    if (kelvin >= k3) {
        *r = 1.0F;
        *g = 1.0F;
        *b = 1.0F;
        return;
    }
    if (kelvin <= k1) {
        t = (float)(kelvin - k0) / (float)(k1 - k0);
        *r = 1.0F;
        *g = lerp(0.52F, 0.78F, t);
        *b = lerp(0.18F, 0.32F, t);
        return;
    }
    if (kelvin <= k2) {
        t = (float)(kelvin - k1) / (float)(k2 - k1);
        *r = 1.0F;
        *g = lerp(0.78F, 0.94F, t);
        *b = lerp(0.32F, 0.82F, t);
        return;
    }
    t = (float)(kelvin - k2) / (float)(k3 - k2);
    *r = 1.0F;
    *g = lerp(0.94F, 1.0F, t);
    *b = lerp(0.82F, 1.0F, t);
}

void set_button_enabled(paf::ui::Widget* button, bool enabled) {
    paf::ui::ButtonBase* native;
    if (button == NULL) {
        return;
    }
    native = reinterpret_cast<paf::ui::ButtonBase*>(button);
    if (enabled) {
        native->Enable(true);
    } else {
        native->Disable(true);
    }
}

int32_t child_index(paf::ui::Widget* parent, paf::ui::Widget* widget) {
    if (parent == NULL || widget == NULL) {
        return -1;
    }
    const int32_t count = parent->GetChildrenNum();
    for (int32_t i = 0; i < count; i++) {
        if (parent->GetChild(i) == widget) {
            return i;
        }
    }
    return -1;
}

bool is_separator_widget(paf::ui::Widget* widget) {
    if (widget == NULL) {
        return false;
    }
    const uint32_t id = widget->GetName().GetIDHash();
    return id == kSeparatorNameId || id == kNetworkSeparatorNameId;
}

paf::ui::Widget* top_level_child(paf::ui::Widget* container, paf::ui::Widget* descendant, int depth) {
    if (container == NULL || descendant == NULL || depth > 8) {
        return NULL;
    }
    const int32_t count = container->GetChildrenNum();
    for (int32_t i = 0; i < count; i++) {
        paf::ui::Widget* entry = container->GetChild(i);
        if (entry == descendant) {
            return entry;
        }
        if (top_level_child(entry, descendant, depth + 1) != NULL) {
            return entry;
        }
    }
    return NULL;
}

paf::ui::Widget* find_psvshell_anchor(paf::ui::Widget* box) {
    if (box == NULL) {
        return NULL;
    }

    paf::ui::Widget* title = box->FindChild(paf::IDParam(kPsvsTitleGroupId));
    if (title == NULL) {
        return NULL;
    }

    paf::ui::Widget* direct = top_level_child(box, title, 0);
    if (direct == NULL) {
        return NULL;
    }

    const int32_t idx = child_index(box, direct);
    if (idx > 0) {
        paf::ui::Widget* prev = box->GetChild(idx - 1);
        if (is_separator_widget(prev)) {
            return prev;
        }
    }

    return direct;
}

}  // namespace

VitawarmImpose::VitawarmImpose(paf::Plugin* plugin, paf::ui::Widget* impose_root, paf::ui::Widget* box)
    : plugin_(plugin), impose_root_(impose_root), box_(box) {
    if (plugin_ == NULL || impose_root_ == NULL || box_ == NULL) {
        failed_ = true;
        return;
    }

    paf::ui::Widget* anchor = find_psvshell_anchor(box_);
    paf::ui::Widget* prev = NULL;
    int anchor_index;
    bool psvs_leading_sep = false;

    // Sony's last native row already draws its own bottom divider inside the
    // row, so it is not a standalone separator widget. If anything is already
    // above our insertion point, do not create another top separator.
    if (anchor != NULL) {
        anchor_index = child_index(box_, anchor);
        if (anchor_index > 0) {
            prev = box_->GetChild(anchor_index - 1);
        }
        psvs_leading_sep = is_separator_widget(anchor);
    } else if (box_->GetChildrenNum() > 0) {
        prev = box_->GetChild(box_->GetChildrenNum() - 1);
    }

    if (prev == NULL) {
        separator_ = create_separator();
    }
    mid_separator_ = create_separator();
    if (anchor != NULL && !psvs_leading_sep) {
        bottom_separator_ = create_separator();
    }

    paf::Plugin::TemplateOpenParam template_param;
    plugin_->TemplateOpen(box_, paf::IDParam(kTemplateId), template_param);

    row_ = child(kVitawarmIdRow);
    kelvin_row_ = child(kIdKelvinRow);
    title_ = child(kIdTitle);
    toggle_ = child(kIdToggle);
    temp_label_ = child(kIdTempLabel);
    kelvin_value_ = child(kIdKelvinValue);
    kelvin_down_ = child(kIdKelvinDown);
    kelvin_up_ = child(kIdKelvinUp);

    if (row_ == NULL || kelvin_row_ == NULL || title_ == NULL || toggle_ == NULL || temp_label_ == NULL ||
        kelvin_value_ == NULL || kelvin_down_ == NULL || kelvin_up_ == NULL) {
        destroy_separators();
        failed_ = true;
        return;
    }

    if (anchor != NULL) {
        if (separator_ != NULL) {
            separator_->SetBehind(anchor);
        }
        row_->SetBehind(anchor);
        if (mid_separator_ != NULL) {
            mid_separator_->SetBehind(anchor);
        }
        kelvin_row_->SetBehind(anchor);
        if (bottom_separator_ != NULL) {
            bottom_separator_->SetBehind(anchor);
        }
    }

    title_->SetString(paf::wstring(L"VitaWarm"));
    temp_label_->SetString(paf::wstring(L"Temp:"));
    kelvin_down_->SetString(paf::wstring(L"-"));
    kelvin_up_->SetString(paf::wstring(L"+"));

    sync_checkbox();
    sync_kelvin();

    toggle_->AddEventCallback(paf::ui::ButtonBase::CB_BTN_DECIDE, &VitawarmImpose::on_toggle, this);
    kelvin_down_->AddEventCallback(paf::ui::ButtonBase::CB_BTN_DECIDE, &VitawarmImpose::on_kelvin, this);
    kelvin_up_->AddEventCallback(paf::ui::ButtonBase::CB_BTN_DECIDE, &VitawarmImpose::on_kelvin, this);

    paf::common::MainThreadCallList::Register(&VitawarmImpose::update, this);
}

VitawarmImpose::~VitawarmImpose() {
    paf::common::MainThreadCallList::Unregister(&VitawarmImpose::update, this);
}

paf::ui::Widget* VitawarmImpose::child(const char* name) const {
    if (box_ == NULL || name == NULL) {
        return NULL;
    }
    return box_->FindChild(paf::IDParam(name));
}

paf::ui::Widget* VitawarmImpose::create_separator() const {
    paf::Plugin* impose = paf::Plugin::Find("impose_plugin");
    if (impose == NULL) {
        return NULL;
    }

    paf::ui::Widget* sep =
        impose->CreateWidget(box_, "plane", paf::IDParam(kSeparatorNameId), paf::IDParam(kSeparatorStyleId));
    if (sep == NULL) {
        return NULL;
    }

    sep->SetSize(paf::math::v4(kSeparatorWidth, kSeparatorHeight, 0.0F, 0.0F));
    return sep;
}

void VitawarmImpose::destroy_separators() {
    if (separator_ != NULL) {
        separator_->DestroyWidget();
        separator_ = NULL;
    }
    if (mid_separator_ != NULL) {
        mid_separator_->DestroyWidget();
        mid_separator_ = NULL;
    }
    if (bottom_separator_ != NULL) {
        bottom_separator_->DestroyWidget();
        bottom_separator_ = NULL;
    }
}

void VitawarmImpose::sync_checkbox() {
    int state;

    if (toggle_ == NULL) {
        return;
    }

    state = vitawarmGetEnabled();
    log_syscall("GET", state);

    paf::ui::CheckBox* box = reinterpret_cast<paf::ui::CheckBox*>(toggle_);
    if (state >= 0) {
        box->SetCheck(state != 0);
    } else {
        box->SetCheck(false);
    }
}

void VitawarmImpose::sync_kelvin() {
    int kelvin;
    wchar_t text[16];
    float r = 1.0F;
    float g = 1.0F;
    float b = 1.0F;

    kelvin = vitawarmGetKelvin();
    log_syscall("KELVIN", kelvin);
    if (kelvin != 0 && (kelvin < 1500 || kelvin > 6300)) {
        kelvin = 2700;
    }

    if (kelvin == 0) {
        text[0] = L'R';
        text[1] = L'e';
        text[2] = L'd';
        text[3] = L' ';
        text[4] = L'L';
        text[5] = L'i';
        text[6] = L'g';
        text[7] = L'h';
        text[8] = L't';
        text[9] = 0;
        r = 1.0F;
        g = 0.22F;
        b = 0.22F;
    } else {
        format_kelvin(kelvin, text, 16);
        kelvin_color(kelvin, &r, &g, &b);
    }

    if (kelvin_value_ != NULL) {
        kelvin_value_->SetString(paf::wstring(text));
        kelvin_value_->SetColor(r, g, b, 1.0F);
    }
    set_button_enabled(kelvin_down_, kelvin != 0);
    set_button_enabled(kelvin_up_, kelvin == 0 || kelvin < 6300);
}

void VitawarmImpose::on_toggle(int32_t type, paf::ui::Handler* self, paf::ui::Event* event, void* userdata) {
    (void)type;
    (void)self;
    (void)event;

    VitawarmImpose* obj = reinterpret_cast<VitawarmImpose*>(userdata);
    int cur;
    int current_checked = 0;
    int next;
    int set_rc;

    if (obj == NULL) {
        return;
    }

    if (obj->toggle_ != NULL) {
        paf::ui::CheckBox* box = reinterpret_cast<paf::ui::CheckBox*>(obj->toggle_);
        current_checked = box->IsChecked() ? 1 : 0;
    }

    cur = vitawarmGetEnabled();
    log_syscall("GET", cur);
    if (cur < 0) {
        cur = current_checked ? 0 : 1;
    }

    next = (cur > 0) ? 0 : 1;
    set_rc = vitawarmSetEnabled(next);
    log_syscall("SET", set_rc);
    obj->sync_checkbox();
}

void VitawarmImpose::on_kelvin(int32_t type, paf::ui::Handler* self, paf::ui::Event* event, void* userdata) {
    (void)type;
    (void)event;

    VitawarmImpose* obj = reinterpret_cast<VitawarmImpose*>(userdata);
    paf::ui::Widget* widget = reinterpret_cast<paf::ui::Widget*>(self);
    int kelvin;
    int next;

    if (obj == NULL || widget == NULL) {
        return;
    }

    kelvin = vitawarmGetKelvin();
    if (kelvin != 0 && (kelvin < 1500 || kelvin > 6300)) {
        kelvin = 2700;
    }

    next = kelvin;
    if (widget->GetName().GetIDHash() == paf::IDParam(kIdKelvinDown).GetIDHash()) {
        if (kelvin == 0) {
            return;
        }
        next = (kelvin <= 1500) ? 0 : (kelvin - 200);
    } else if (widget->GetName().GetIDHash() == paf::IDParam(kIdKelvinUp).GetIDHash()) {
        next = (kelvin == 0) ? 1500 : (kelvin + 200);
    } else {
        return;
    }

    if (next > 6300) {
        next = 6300;
    }

    log_syscall("SETK", vitawarmSetKelvin(next));
    obj->sync_kelvin();
}

void VitawarmImpose::update(void* arg) {
    VitawarmImpose* self = reinterpret_cast<VitawarmImpose*>(arg);
    if (self == NULL) {
        return;
    }

    if (self->impose_root_ == NULL || self->impose_root_->FindChild(paf::IDParam(kVitawarmQuickMenuBoxId)) == NULL) {
        delete self;
    }
}
