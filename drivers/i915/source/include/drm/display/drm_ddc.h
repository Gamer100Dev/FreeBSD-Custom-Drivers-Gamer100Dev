/* SPDX-License-Identifier: MIT */
#ifndef DRM_DISPLAY_DDC_H
#define DRM_DISPLAY_DDC_H
struct i2c_adapter;
struct i2c_msg;

int drm_ddc_register(struct i2c_adapter *);
void drm_ddc_unregister(struct i2c_adapter *);
int drm_ddc_gpio(struct i2c_adapter *, struct i2c_msg *, int);
int drm_ddc_transfer(struct i2c_adapter *, struct i2c_msg *, int);
int drm_ddc_transfer_locked(struct i2c_adapter *, struct i2c_msg *, int);
#endif
