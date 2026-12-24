//
//  carDataVariables.h
//
//  Created by Ross Klonowski on January 16 2021.
//

#ifndef carDataVariables_h
#define carDataVariables_h

extern double nominalEnergyRemaining;
extern int expectedEnergyRemaining;
extern double nominalFullPackEnergy;
extern double energyBuffer;

extern double batteryCoolTarget;
extern double batteryHeatTarget;

extern double frontInverterTemp;
extern double rearInverterTemp;

extern double minBattTemp;
extern double maxBattTemp;
extern double avgBattTemp;

extern int cabin_humidity;
extern int cabin_temp;

extern double maxRegen;
extern double maxDischarge;

extern double frontPower;
extern double rearPower;
extern double frontPowerLimit;
extern double rearPowerLimit;

extern double battVolts;
extern double battAmps;
extern double battPower;

extern int frontTorque;
extern int rearTorque;

extern double socAVE;
extern double battTempPct;

extern double coolantFlowBatActual;
extern double coolantFlowPTActual;

extern double tempCoolandBatInlet;
extern double tempCoolandBatPTlet;

extern double chargeLineVoltage;
extern double chargeLineCurrent;
extern double chargeLinePower;

extern int displayOn;

extern float odometer;

// custom signals
extern double UIspeed;
extern double temp_UIspeed;
extern double testZeroToSixty;
extern int masterUpTime;
extern unsigned long lastCanMillis;
extern bool canSeen;

#endif
