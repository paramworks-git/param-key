// Renders bridge packets (S, L, B, M; docs/protocol.md) onto the LVGL widgets
// declared in remote_core.yaml. Board-independent.
#pragma once

#include "esphome/core/defines.h"
#ifdef USE_PARAM_KEY_REMOTE  // param_key: role: remote

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "lvgl.h"
#include "pk_protocol.h"

namespace pk {

constexpr size_t LIST_ROWS = 6;

struct Ui {
  lv_obj_t *mode{nullptr};
  lv_obj_t *hotkeys[4]{};
  lv_obj_t *msg_box{nullptr};
  lv_obj_t *msg{nullptr};
  lv_obj_t *status{nullptr};
  lv_obj_t *title{nullptr};
  lv_obj_t *subtitle{nullptr};
  lv_obj_t *bar{nullptr};
  lv_obj_t *value{nullptr};
  lv_obj_t *list{nullptr};
  lv_obj_t *list_title{nullptr};
  lv_obj_t *rows[LIST_ROWS]{};
  uint32_t msg_until{0};

  static constexpr uint32_t SETTLE_MS = 1000;

  static const std::string &field(const std::vector<std::string> &f, size_t i) {
    static const std::string EMPTY;
    return i < f.size() ? f[i] : EMPTY;
  }

  static void set_hidden(lv_obj_t *obj, bool hidden) {
    if (hidden)
      lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else
      lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
  }

  // Returns true if the packet was a screen update.
  bool handle(char type, const std::vector<std::string> &f, uint32_t now) {
    switch (type) {
      case 'S': {
        lv_label_set_text(this->mode, field(f, 0).c_str());
        lv_label_set_text(this->title, field(f, 1).c_str());
        lv_label_set_text(this->subtitle, field(f, 2).c_str());
        int value = atoi(field(f, 3).c_str());
        set_hidden(this->bar, value < 0);
        if (value >= 0)
          lv_bar_set_value(this->bar, value > 100 ? 100 : value, LV_ANIM_OFF);
        lv_label_set_text(this->value, field(f, 4).c_str());
        set_hidden(this->list, true);
        set_hidden(this->status, false);
        this->list_shown_ = false;
        this->pending_ = 0;
        return true;
      }
      case 'L':
        this->list_packet_(f);
        return true;
      case 'B':
        for (size_t i = 0; i < 4; i++)
          lv_label_set_text(this->hotkeys[i], field(f, i).c_str());
        return true;
      case 'M':
        lv_label_set_text(this->msg, field(f, 0).c_str());
        set_hidden(this->msg_box, false);
        this->msg_until = now + 1000u * static_cast<uint32_t>(atoi(field(f, 1).c_str()));
        return true;
      default:
        return false;
    }
  }

  // Up and down on a list move the highlight here at once; Home Assistant's L packet for the same key
  // confirms it. HA's list (screen.py) moves the cursor one row, stopping at the ends, and shows the
  // window max(0, min(cursor - 2, rows - 6)). So the window can't scroll when the list has fewer than
  // 6 rows, nor on a move from any row but the third (with 6 rows shown there may be more); those
  // moves wait for HA.
  void local_key(KeyEvent event, const char *name, uint32_t now) {
    if (!this->list_shown_ || this->cursor_ < 0 || (event != PRESS && event != REPEAT))
      return;
    int step = strcmp(name, "down") == 0 ? 1 : strcmp(name, "up") == 0 ? -1 : 0;
    if (step == 0 || (this->count_ == static_cast<int>(LIST_ROWS) && this->cursor_ == 2))
      return;
    int next = this->cursor_ + step;
    if (next < 0 || next >= this->count_)
      return;  // at the end: HA doesn't move either
    this->show_cursor_(next);
    this->pending_++;
    this->last_local_ = now;
  }

  void tick(uint32_t now) {
    // A reply lost, or HA saw it differently: after a pause, show HA's last list as sent.
    if (this->pending_ > 0 && now - this->last_local_ >= SETTLE_MS) {
      this->pending_ = 0;
      if (!this->last_list_.empty())
        this->show_list_(this->last_list_);
    }
    if (this->msg_until != 0 && static_cast<int32_t>(now - this->msg_until) >= 0) {
      set_hidden(this->msg_box, true);
      this->msg_until = 0;
    }
  }

 protected:
  void list_packet_(const std::vector<std::string> &f) {
    // The bridge resends its cached screen with every hello (each wake, each battery reading). While
    // the remote waits for HA, an exact copy of the last list is that resend, not an answer to a key:
    // every answer to a move changes the cursor.
    if (this->pending_ > 0 && f == this->last_list_)
      return;
    bool same = this->list_shown_ && field(f, 0) == field(this->last_list_, 0) &&
                field(f, 1) == field(this->last_list_, 1) && f.size() == this->last_list_.size();
    this->last_list_ = f;
    if (same && this->pending_ > 0) {
      // A reply to a key the remote already moved for. Until the last one is in, keep the
      // remote's highlight so an earlier reply can't pull it back; take the rows' text.
      this->pending_--;
      if (this->pending_ > 0) {
        int keep = this->cursor_;
        this->show_list_(f);
        this->show_cursor_(keep);
        return;
      }
    }
    this->pending_ = 0;
    this->show_list_(f);
  }

  void show_list_(const std::vector<std::string> &f) {
    lv_label_set_text(this->mode, field(f, 0).c_str());
    lv_label_set_text(this->list_title, field(f, 1).c_str());
    this->count_ = f.size() > 3 ? static_cast<int>(std::min(f.size() - 3, LIST_ROWS)) : 0;
    for (size_t i = 0; i < LIST_ROWS; i++) {
      size_t idx = 3 + i;
      set_hidden(this->rows[i], idx >= f.size());
      lv_label_set_text(this->rows[i], field(f, idx).c_str());
    }
    this->show_cursor_(atoi(field(f, 2).c_str()));
    set_hidden(this->status, true);
    set_hidden(this->list, false);
    this->list_shown_ = true;
  }

  void show_cursor_(int cursor) {
    this->cursor_ = cursor < this->count_ ? cursor : -1;
    for (size_t i = 0; i < LIST_ROWS; i++) {
      if (static_cast<int>(i) == this->cursor_)
        lv_obj_add_state(this->rows[i], LV_STATE_CHECKED);
      else
        lv_obj_clear_state(this->rows[i], LV_STATE_CHECKED);
    }
  }

  std::vector<std::string> last_list_;
  bool list_shown_{false};
  int count_{0};
  int cursor_{-1};
  uint8_t pending_{0};
  uint32_t last_local_{0};
};

inline Ui ui;

}  // namespace pk

#endif  // USE_PARAM_KEY_REMOTE
