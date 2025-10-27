#include "data/block.h"
#include "utils.h"

void block_t::dump() const {
    ::dump(data_);
}
