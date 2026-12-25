#include "lumen/lumen_location_provider.h"

#include <utility>

namespace kibaos {

LumenLocationProvider::LumenLocationProvider() : LocationProvider(nullptr) {}

void LumenLocationProvider::RequestLocation(
    base::TimeDelta timeout,
    bool use_wifi,
    bool use_cell_towers,
    ResponseCallback callback) {
  ash::Geoposition position;
  position.status = ash::Geoposition::STATUS_NETWORK_ERROR;
  std::move(callback).Run(position, /*server_error=*/true, base::TimeDelta());
}

}  // namespace kibaos
