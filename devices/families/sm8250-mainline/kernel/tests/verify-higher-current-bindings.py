#!/usr/bin/env python3
"""Focused schema and passive-sensor checks, not a full dt-schema validation."""
import argparse
import copy
from pathlib import Path
import re
import yaml
import jsonschema

p=argparse.ArgumentParser()
p.add_argument("--binding",type=Path,required=True)
p.add_argument("--dts",type=Path,required=True)
p.add_argument("--higher-opt-in",action="store_true",help="Check an explicitly selected paired higher-current DTS")
p.add_argument("--boot-input-request",action="store_true",help="Check selected guarded higher startup intent")
p.add_argument("--input-ceiling",type=int,choices=[1800000,3000000],default=1800000)
a=p.parse_args()
assert not a.boot_input_request or a.higher_opt_in, "Boot intent requires paired higher limits"
assert a.input_ceiling == 1800000 or a.higher_opt_in, "3 A requires explicit hardware opt-in"
b=yaml.safe_load(a.binding.read_text())
props=b["properties"]
assert props["qcom,higher-input-current-microamp"]["enum"]==[1800000,3000000]
assert props["qcom,higher-charge-current-microamp"]["const"]==2000000
assert props["qcom,boot-input-current-microamp"]["const"]==1800000
assert props["qcom,higher-current-taper-microvolt"]["const"]==4250000
# Exercise new local constraints while the Linux schema owns common properties.
s={"type":"object","properties":copy.deepcopy(props),
   "allOf":[x for x in b["allOf"] if "$ref" not in x],
   "dependentRequired":b["dependentRequired"]}
for value in s["properties"].values():
    if isinstance(value,dict): value.pop("$ref",None)
base={"qcom,software-charge-safety":True,"qcom,fuel-gauge":1,
      "monitored-battery":1,"power-supplies":[1],
      "input-current-limit-microamp":900000,"qcom,usb-powered-charge-hold":True,
      "qcom,active-charge-current-microamp":1000000,
      "io-channels":[1,2],"io-channel-names":["usbin_i","usbin_v"]}
high=base|{"qcom,higher-input-current-microamp":1800000,
           "qcom,higher-charge-current-microamp":2000000,
           "io-channels":[1,2,3],"io-channel-names":["usbin_i","usbin_v","charging_skin"]}
# Kernel dt-schema turns the tuple-style items into JSON Schema prefixItems.
def normalize(x):
    if isinstance(x,dict):
        if isinstance(x.get("items"),list):
            x["prefixItems"]=x.pop("items")
        for y in x.values(): normalize(y)
    elif isinstance(x,list):
        for y in x: normalize(y)
normalize(s)
v=jsonschema.Draft202012Validator(s)
assert not list(v.iter_errors(base)), list(v.iter_errors(base))
assert not list(v.iter_errors(high)), list(v.iter_errors(high))
high3=high|{"qcom,higher-input-current-microamp":3000000}
assert not list(v.iter_errors(high3)), list(v.iter_errors(high3))
taper=high|{"qcom,higher-current-taper-microvolt":4250000}
assert not list(v.iter_errors(taper)), list(v.iter_errors(taper))
assert not list(v.iter_errors(taper|{"qcom,higher-input-current-microamp":3000000}))
for key in ["qcom,software-charge-safety","qcom,fuel-gauge","monitored-battery",
            "power-supplies","input-current-limit-microamp","qcom,usb-powered-charge-hold",
            "qcom,active-charge-current-microamp","qcom,higher-input-current-microamp",
            "qcom,higher-charge-current-microamp"]:
    x=copy.deepcopy(taper);del x[key]
    assert list(v.iter_errors(x)), x
for voltage in [0,4150000,4249999,4250001,4400000]:
    assert list(v.iter_errors(taper|{"qcom,higher-current-taper-microvolt":voltage}))
boot=high|{"qcom,boot-input-current-microamp":1800000}
assert not list(v.iter_errors(boot)), list(v.iter_errors(boot))
assert not list(v.iter_errors(high3|{"qcom,boot-input-current-microamp":1800000}))
assert list(v.iter_errors(high3|{"qcom,boot-input-current-microamp":3000000}))
invalid=[]
for key in ["qcom,higher-input-current-microamp","qcom,higher-charge-current-microamp",
            "qcom,active-charge-current-microamp","qcom,usb-powered-charge-hold"]:
    x=copy.deepcopy(high);del x[key];invalid.append(x)
invalid += [high|{"qcom,higher-input-current-microamp":1500000},
            high|{"qcom,higher-input-current-microamp":2000000},
            high|{"qcom,higher-charge-current-microamp":1800000},
            high|{"io-channel-names":["usbin_i","usbin_v"]},
            base|{"io-channel-names":["usbin_i","usbin_v","charging_skin"]}]
for x in invalid: assert list(v.iter_errors(x)), x
for key in ["qcom,higher-input-current-microamp","qcom,higher-charge-current-microamp"]:
    x=copy.deepcopy(boot);del x[key]
    assert list(v.iter_errors(x)), x
for value in [0,500000,900000,1800001,2000000]:
    assert list(v.iter_errors(boot|{"qcom,boot-input-current-microamp":value}))
text=a.dts.read_text()
if a.boot_input_request:
    assert re.search(r'qcom,boot-input-current-microamp\s*=\s*<1800000>;',text)
else:
    assert "qcom,boot-input-current-microamp" not in text, "ordinary startup intent must stay absent"
assert re.search(r'&pm8150b_adc\s*\{\s*channel@4d\s*\{[^}]*reg = <ADC5_AMUX_THM1_100K_PU>;[^}]*qcom,pre-scaling = <1 1>;[^}]*qcom,ratiometric;[^}]*qcom,hw-settle-time = <200>;[^}]*label = "charging_skin_therm";',text,re.S)
if a.higher_opt_in:
    assert re.search(r'qcom,higher-current-taper-microvolt\s*=\s*<4250000>;',text)
    for name,value in (("input-current-limit-microamp",900000),
                       ("qcom,active-charge-current-microamp",1000000),
                       ("qcom,higher-input-current-microamp",a.input_ceiling),
                       ("qcom,higher-charge-current-microamp",2000000),
                       ("constant-charge-current-max-microamp",2000000)):
        assert re.search(re.escape(name)+r"\s*=\s*<"+str(value)+r">;",text),name
    assert '"usbin_i", "usbin_v", "charging_skin"' in text
    print("PASS: focused schema cases, passive sensor and selected paired higher-current DTS; input ceiling",a.input_ceiling)
else:
    assert "qcom,higher-current-taper-microvolt" not in text, "ordinary DTS must not opt into taper"
    assert "qcom,higher-input-current-microamp" not in text, "ordinary DTS must not opt into higher charging"
    print("PASS: focused schema cases and passive PM8150B THM1 mapping; ordinary higher opt-in remains absent")
