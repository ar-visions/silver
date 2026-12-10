#ifndef GALAXY_H
#define GALAXY_H

// rows far to near from the eye, their numbers as floats
void galaxy_sort(const float* rows, int stride, int n,
                 float ex, float ey, float ez, float* order);

// rows' slots: 0-2 middle, 7 mass, 11 spread, 15 kind
void* galaxy_sim_new(const float* rows, int n);
// on by myr: whole 1 Myr steps, the rest owed
void  galaxy_sim_run(void* sim, float myr);
// as galaxy_sort, from where they are now
void  galaxy_sim_sort(void* sim, float ex, float ey, float ez,
                      float* order);
// each Gaussian's x y z (kpc) and turn about y since the start
void  galaxy_sim_put(void* sim, float* out);
float galaxy_sim_time(void* sim);
void  galaxy_sim_free(void* sim);
// a tiling noise volume n^3 (rgba8, four noises), period cells
void  galaxy_noise3d(unsigned char* out, int n, int period);

#endif
