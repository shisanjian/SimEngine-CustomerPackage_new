// ============================================================
// 【机载雷达】RadarSensor.ned
// C++：models::RadarSensor
// 作战飞机挂载用，不是 RadarScenario 里的独立地面雷达。
// ============================================================

package simengine.sensors;

import simengine.platform.ComponentBase;

simple RadarSensor extends ComponentBase
{
    parameters:
        componentId = default("radar");
        double rangeKm = default(80);
        double scanInterval @unit(s) = default(1s);
        bool detectFriendly = default(false);
        @class(RadarSensor);
}
