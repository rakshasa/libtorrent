#include "config.h"

#include "peer_factory.h"

#include "peer_connection_leech.h"
#include "peer_connection_metadata.h"

namespace torrent {

PeerConnectionBase*
createPeerConnectionDefault(bool encrypted) {
  PeerConnectionBase* pc = new PeerConnection<download::Download::CONNECTION_LEECH>;

  return pc;
}

PeerConnectionBase*
createPeerConnectionSeed(bool encrypted) {
  PeerConnectionBase* pc = new PeerConnection<download::Download::CONNECTION_SEED>;

  return pc;
}

PeerConnectionBase*
createPeerConnectionInitialSeed(bool encrypted) {
  PeerConnectionBase* pc = new PeerConnection<download::Download::CONNECTION_INITIAL_SEED>;

  return pc;
}

PeerConnectionBase*
createPeerConnectionMetadata(bool encrypted) {
  PeerConnectionBase* pc = new PeerConnectionMetadata;

  return pc;
}

} // namespace torrent
