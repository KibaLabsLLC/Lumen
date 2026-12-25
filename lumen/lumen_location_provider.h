#ifndef LUMEN_LUMEN_LOCATION_PROVIDER_H_
#define LUMEN_LUMEN_LOCATION_PROVIDER_H_

#include "chromeos/ash/components/geolocation/location_provider.h"

namespace kibaos {

class LumenLocationProvider : public ash::LocationProvider {
 public:
  LumenLocationProvider();

  void RequestLocation(base::TimeDelta timeout,
                       bool use_wifi,
                       bool use_cell_towers,
                       ResponseCallback callback) override;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_LOCATION_PROVIDER_H_
