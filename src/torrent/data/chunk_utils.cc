#include "config.h"

#include "chunk_utils.h"

#include "torrent/download/download.h"
#include "data/chunk_list.h"
#include "torrent/data/file.h"
#include "download/download_core.h"

namespace torrent {

std::vector<vm_mapping>
chunk_list_mapping(download::Download* download) {
  ChunkList* chunk_list = download->ptr()->main()->chunk_list();

  std::vector<vm_mapping> mappings;

  for (const auto& chunk : *chunk_list) {
    if (!chunk.is_valid())
      continue;

    for (const auto& itr2 : *chunk.chunk()) {
      if (itr2.mapped() != ChunkPart::MAPPED_MMAP)
        continue;

      vm_mapping val = {itr2.chunk().ptr(), itr2.chunk().size_aligned()};
      mappings.push_back(val);
    }
  }

  return mappings;
}

} // namespace torrent
