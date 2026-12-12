// The meter's current transformers from the web_device_dashboard backend. Reuse via the @da
// alias; inject base (`${basePath}/api/device`) and a fetch wrapper. Present when
// `capabilities.meter` is; otherwise the three routes answer `404`.
import { createHttp, type HttpOptions } from './http'
import type { MeterResetPayload, MeterSavePayload, MeterSettings } from './types'

export interface MeterApi {
  /** GET /meter — every phase with a current transformer, in force and from the YAML; `503` when
   *  the loop task does not take it. */
  get(): Promise<MeterSettings>
  /** POST /meter/save — change a phase's transformer, in force at once; answers what GET would
   *  after it. The refusals are on MeterSavePayload. */
  save(payload: MeterSavePayload): Promise<MeterSettings>
  /** POST /meter/reset — put a phase back to its YAML values; answers what GET would after it.
   *  The refusals are on MeterResetPayload. */
  reset(payload: MeterResetPayload): Promise<MeterSettings>
}

export function createMeterApi(options: HttpOptions): MeterApi {
  const http = createHttp(options)
  return {
    get() {
      return http.jget<MeterSettings>('/meter')
    },
    save(payload) {
      return http.jpost<MeterSettings>('/meter/save', payload)
    },
    reset(payload) {
      return http.jpost<MeterSettings>('/meter/reset', payload)
    }
  }
}
