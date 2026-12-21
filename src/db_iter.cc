#include "db_iter.h"

#include "lsm/internal_key.h"

namespace lsm {

void DBIter::SeekToFirst() { it_->SeekToFirst(); FindNextUserEntry(false); }

void DBIter::Seek(std::string_view target) {
  it_->Seek(MakeInternalKey(target, seq_, kTypeValue));
  FindNextUserEntry(false);
}

void DBIter::Next() {
  it_->Next();
  FindNextUserEntry(true);  // saved_key_ is the key just returned: hide its older versions
}

void DBIter::FindNextUserEntry(bool skipping) {
  while (it_->Valid()) {
    ParsedInternalKey p;
    if (!ParseInternalKey(it_->key(), &p)) { status_ = Status::Corruption("bad internal key"); valid_ = false; return; }
    if (p.sequence <= seq_) {
      if (p.type == kTypeDeletion) {
        saved_key_.assign(p.user_key.data(), p.user_key.size());
        skipping = true;
      } else if (skipping && p.user_key <= std::string_view(saved_key_)) {
        // older version of a key already emitted or deleted
      } else {
        saved_key_.assign(p.user_key.data(), p.user_key.size());
        valid_ = true;
        return;
      }
    }
    it_->Next();
  }
  valid_ = false;
}

}  // namespace lsm
