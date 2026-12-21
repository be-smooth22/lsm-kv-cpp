#pragma once
#include <memory>
#include <vector>

#include "lsm/iterator.h"

namespace lsm {

// N-way merge of internal-key iterators. Linear scan for the minimum: the
// child count is small (memtables + L0 files + one iterator per deeper level).
std::unique_ptr<Iterator> NewMergingIterator(std::vector<std::unique_ptr<Iterator>> children);

}  // namespace lsm
