//
//  carDataVariables.cpp
//

#include "carDataVariables.h"

double nominalEnergyRemaining = 0.0;
int expectedEnergyRemaining = 0;
double nominalFullPackEnergy = 0.0;
double energyBuffer = 0.0;

double batteryCoolTarget = 0.0;
double batteryHeatTarget = 0.0;

double frontInverterTemp = 0.0;
double rearInverterTemp = 0.0;

double minBattTemp = 0.0;
double maxBattTemp = 0.0;
double avgBattTemp = 0.0;

int cabin_humidity = 0;
int cabin_temp = 0;

double maxRegen = 0.0;
double maxDischarge = 0.0;

double frontPower = 0.0;
double rearPower = 0.0;
double frontPowerLimit = 0;
double rearPowerLimit = 0;

double battVolts = 0.0;
double battAmps = 0.0;
double battPower = 0.0;

int frontTorque = 0;
int rearTorque = 0;

double socAVE = 0.0;
double battTempPct = 0.0;

double coolantFlowBatActual = 0.0;
double coolantFlowPTActual = 0.0;

double tempCoolandBatInlet = 0;
double tempCoolandBatPTlet = 0;

double chargeLineVoltage = 0;
double chargeLineCurrent = 0;
double chargeLinePower = 0;

int displayOn = 0;

float odometer = 0.0;

double UIspeed = 0.0;
double temp_UIspeed = 0.0;
double testZeroToSixty = 0.0;
int masterUpTime = 0;
unsigned long lastCanMillis = 0;
bool canSeen = false;
