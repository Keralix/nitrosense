#include <linux/module.h>
#include <linux/wmi.h>
#include <linux/platform_device.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Tome");
MODULE_DESCRIPTION("Acer Nitro AN517-52 fan control");

#define NITRO_WMI_GUID "7A4DDFE7-5B5D-40B4-8595-4408E0CC7F56"

#define METHOD_SET_FAN_BEHAVIOR  14
#define METHOD_GET_FAN_BEHAVIOR  15
#define METHOD_SET_FAN_SPEED     16
#define METHOD_GET_FAN_SPEED     17

#define FAN_CPU  0x01
#define FAN_GPU  0x04

#define FAN_MODE_AUTO    1
#define FAN_MODE_TURBO   2
#define FAN_MODE_CUSTOM  3

#define FAN_SPEED_ID_MASK     GENMASK_ULL(7, 0)
#define FAN_SPEED_VALUE_MASK  GENMASK_ULL(15, 8)
#define FAN_SPEED_STATUS_MASK GENMASK_ULL(7, 0)

static int wmi_exec(u32 method_id, u64 input, u64 *output)
{
    struct acpi_buffer result = { ACPI_ALLOCATE_BUFFER, NULL };
    struct acpi_buffer in_buf;
    union acpi_object *obj;
    acpi_status status;
    u32 in32 = (u32)input;

    in_buf.length = sizeof(u32);
    in_buf.pointer = &in32;

    status = wmi_evaluate_method(NITRO_WMI_GUID, 0, method_id, &in_buf, &result);
    if (ACPI_FAILURE(status))
        return -EIO;

    obj = result.pointer;
    if (!obj || obj->type != ACPI_TYPE_BUFFER) {
        kfree(result.pointer);
        return -EIO;
    }

    if (obj->buffer.length >= 8)
        *output = *(u64 *)obj->buffer.pointer;
    else if (obj->buffer.length >= 4)
        *output = *(u32 *)obj->buffer.pointer;

    kfree(result.pointer);
    return 0;
}


static int set_fan_mode(u8 mode)
{
    u64 config1 = 0, config2 = 0;
    u64 input, result = 0;

    config2 |= 1;        // cpu fan
    config2 |= 1 << 1;   // i=0 (cpu+gpu loop)
    config2 |= 1 << 2;   // i=1 (cpu+gpu loop)
    config2 |= 1 << 3;   // i=0 (gpu loop)

   
    config1 |= mode;           // cpu fan mode (bit 0)
    config1 |= mode << 2;      // i=0 mode (bits 2-3)
    config1 |= mode << 4;      // i=1 mode (bits 4-5)
    config1 |= mode << 6;      // i=0 gpu mode (bits 6-7)

  
    input = config2 | (config1 << 16);

    pr_info("nitro_wmi: set_fan_mode=%u input=0x%llx\n", mode, input);
    return wmi_exec(METHOD_SET_FAN_BEHAVIOR, input, &result);
}

static int get_fan_speed(u8 fan_id, u8 *speed)
{
    u64 input = 0, result = 0;
    int ret;

    input |= FIELD_PREP(FAN_SPEED_ID_MASK, fan_id);
    ret = wmi_exec(METHOD_GET_FAN_SPEED, input, &result);
    if (ret)
        return ret;

    if (FIELD_GET(FAN_SPEED_STATUS_MASK, result))
        return -EIO;

    *speed = FIELD_GET(FAN_SPEED_VALUE_MASK, result);
    return 0;
}

static int set_fan_speed(u8 fan_id, u8 speed)
{
    u64 input = 0, result = 0;

    input |= FIELD_PREP(FAN_SPEED_ID_MASK, fan_id);
    input |= FIELD_PREP(FAN_SPEED_VALUE_MASK, speed);
    return wmi_exec(METHOD_SET_FAN_SPEED, input, &result);
}

                
static ssize_t fan_cpu_speed_show(struct device *dev,
                                   struct device_attribute *attr, char *buf)
{
    u8 speed = 0;
    int ret = get_fan_speed(FAN_CPU, &speed);
    if (ret) return ret;
    return scnprintf(buf, PAGE_SIZE, "%u\n", speed);
}

static ssize_t fan_gpu_speed_show(struct device *dev,
                                   struct device_attribute *attr, char *buf)
{
    u8 speed = 0;
    int ret = get_fan_speed(FAN_GPU, &speed);
    if (ret) return ret;
    return scnprintf(buf, PAGE_SIZE, "%u\n", speed);
}

        
static ssize_t fan_cpu_speed_store(struct device *dev,
                                    struct device_attribute *attr,
                                    const char *buf, size_t count)
{
    u8 speed;
    if (kstrtou8(buf, 10, &speed)) return -EINVAL;
    if (speed > 100) return -EINVAL;
    if (set_fan_speed(FAN_CPU, speed)) return -EIO;
    return count;
}

static ssize_t fan_gpu_speed_store(struct device *dev,
                                    struct device_attribute *attr,
                                    const char *buf, size_t count)
{
    u8 speed;
    if (kstrtou8(buf, 10, &speed)) return -EINVAL;
    if (speed > 100) return -EINVAL;
    if (set_fan_speed(FAN_GPU, speed)) return -EIO;
    return count;
}

static ssize_t fan_mode_show(struct device *dev,
                              struct device_attribute *attr, char *buf)
{
    return scnprintf(buf, PAGE_SIZE, "auto turbo custom\n");
}

static ssize_t fan_mode_store(struct device *dev,
                               struct device_attribute *attr,
                               const char *buf, size_t count)
{
    int ret;

    
    if (strncmp(buf, "auto", 4) == 0) {
        ret = set_fan_mode(FAN_MODE_AUTO);
    } else if (strncmp(buf, "turbo", 5) == 0) {
        ret = set_fan_mode(FAN_MODE_TURBO);
    } else if (strncmp(buf, "custom", 6) == 0) {
        ret = set_fan_mode(FAN_MODE_CUSTOM);
    } else {
        return -EINVAL;
    }

    if (ret) return -EIO;
    return count;
}

DEVICE_ATTR_RW(fan_cpu_speed);
DEVICE_ATTR_RW(fan_gpu_speed);
DEVICE_ATTR_RW(fan_mode);

static struct attribute *nitro_attrs[] = {
    &dev_attr_fan_cpu_speed.attr,
    &dev_attr_fan_gpu_speed.attr,
    &dev_attr_fan_mode.attr,
    NULL
};

static const struct attribute_group nitro_group = {
    .attrs = nitro_attrs,
};

static struct platform_device *nitro_pdev;
static struct platform_driver nitro_driver = {
    .driver = { .name = "nitro-wmi" },
};

static int __init nitro_init(void)
{
    int ret;

    if (!wmi_has_guid(NITRO_WMI_GUID)) {
        pr_err("nitro_wmi: WMI GUID not found!\n");
        return -ENODEV;
    }

    pr_info("nitro_wmi: Acer Nitro fan control loaded\n");

    ret = platform_driver_register(&nitro_driver);
    if (ret) return ret;

    nitro_pdev = platform_device_register_data(NULL, "nitro-wmi",
                                                PLATFORM_DEVID_NONE,
                                                NULL, 0);
    if (IS_ERR(nitro_pdev)) {
        platform_driver_unregister(&nitro_driver);
        return PTR_ERR(nitro_pdev);
    }

    ret = sysfs_create_group(&nitro_pdev->dev.kobj, &nitro_group);
    if (ret) {
        platform_device_unregister(nitro_pdev);
        platform_driver_unregister(&nitro_driver);
        return ret;
    }

    return 0;
}

static void __exit nitro_exit(void)
{
    
    set_fan_mode(FAN_MODE_AUTO);
    sysfs_remove_group(&nitro_pdev->dev.kobj, &nitro_group);
    platform_device_unregister(nitro_pdev);
    platform_driver_unregister(&nitro_driver);
    pr_info("nitro_wmi: unloaded\n");
}

module_init(nitro_init);
module_exit(nitro_exit);
