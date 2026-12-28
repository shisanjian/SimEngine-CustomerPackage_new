package simengine.scenarios;

import simengine.acceptance.AcceptanceProbe;

network AcceptanceQuery
{
    submodules:
        probe: AcceptanceProbe { mode = "query"; }
}

network AcceptanceOrder
{
    submodules:
        probe: AcceptanceProbe { mode = "order"; }
}

network AcceptanceOnce
{
    submodules:
        probe: AcceptanceProbe { mode = "once"; }
}

network AcceptancePeriod
{
    submodules:
        probe: AcceptanceProbe { mode = "period"; }
}

network AcceptanceFault
{
    submodules:
        probe: AcceptanceProbe { mode = "fault"; }
}

network AcceptanceStep
{
    submodules:
        probe: AcceptanceProbe { mode = "step"; }
}

network AcceptanceMillis
{
    submodules:
        probe: AcceptanceProbe { mode = "millis"; }
}

network AcceptanceClock
{
    submodules:
        left: AcceptanceProbe { mode = "clock"; }
        right: AcceptanceProbe { mode = "clock"; }
}

network AcceptanceStop
{
    submodules:
        probe: AcceptanceProbe { mode = "stop"; }
}

network AcceptanceScale
{
    submodules:
        probe: AcceptanceProbe { mode = "scale"; durationSec = 0.2; }
}

network AcceptanceScaleSwitch
{
    submodules:
        probe: AcceptanceProbe { mode = "scale"; durationSec = 0.2; switchScale = true; }
}

network AcceptanceScale1x
{
    submodules:
        probe: AcceptanceProbe { mode = "scale"; durationSec = 0.4; }
}

network AcceptanceScale16x
{
    submodules:
        probe: AcceptanceProbe { mode = "scale"; durationSec = 2.0; }
}

network AcceptanceScaleHalf
{
    submodules:
        probe: AcceptanceProbe { mode = "scale"; durationSec = 0.4; }
}

network AcceptancePump
{
    submodules:
        probe: AcceptanceProbe { mode = "pump"; }
}

network AcceptanceCycle
{
    submodules:
        probe: AcceptanceProbe { mode = "cycle"; }
}
