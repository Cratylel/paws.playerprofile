// Ion Mod Settings for paws.playerprofile. The native plugin reads these
// convars when it loads settings.cfg and profile.cfg at startup.
#if PAWS_PLAYERPROFILE

global function PawsPlayerProfile_SettingsInit

void function PawsPlayerProfile_SettingsInit()
{
    ModSettings_AddModTitle( "paws.playerprofile" )
    ModSettings_AddModCategory( "Archived configs" )
    ModSettings_AddSetting( "paws_playerprofile_max_mb", "Maximum archived config size (MiB)", "int" )
    ModSettings_AddSetting( "paws_playerprofile_log", "Log loaded config sizes", "bool" )
}

#endif // PAWS_PLAYERPROFILE
