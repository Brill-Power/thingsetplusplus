/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/drivers/eeprom.h>
#include <zephyr/ztest.h>
#ifdef CONFIG_USERSPACE
#include <zephyr/app_memory/app_memdomain.h>
#endif

#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <thingset++/ThingSetPersistence.hpp>
#include <array>

LOG_MODULE_REGISTER(thingsetplusplustest, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

using namespace ThingSet;

static const struct device *eepromDevice = DEVICE_DT_GET(DT_CHOSEN(thingset_eeprom));

/*
 * With CONFIG_USERSPACE (see userspace.conf) the tests run in user mode. Persistence
 * has no kernel objects of its own: it reads and writes the EEPROM through the driver.
 * A thread needs two things for it, as in an application:
 *
 * - The globals of ThingSet++ and its own are in a partition that it can reach (see
 *   CMakeLists.txt).
 * - It has been given access to the EEPROM, in supervisor mode.
 */
#ifdef CONFIG_USERSPACE
K_APPMEM_PARTITION_DEFINE(thingset_partition);
#endif

ThingSetReadWriteProperty<float> totalVoltage { 0x300, 0, "totalVoltage", 24.0f };

ThingSetReadWriteProperty<uint32_t, Subset::persisted> identifier { 0x20, 0, "identifier", 1 };

ZTEST_USER(ZephyrPersistence, test_persistence)
{
    ThingSetPersistence persistence(eepromDevice);
    zassert_true(persistence.save());
    identifier = 10;
    zassert_true(persistence.load());
    zassert_equal(1, identifier.getValue());
}

/* An EEPROM on which every write fails, to exercise the retry and give-up path. */
static int failingEepromWrites;

static int failingEepromRead(const struct device *, off_t, void *, size_t)
{
    return 0;
}

static int failingEepromWrite(const struct device *, off_t, const void *, size_t)
{
    failingEepromWrites++;
    return -EIO;
}

static size_t failingEepromSize(const struct device *)
{
    return 4096;
}

static const struct eeprom_driver_api failingEepromApi = {
    .read = failingEepromRead,
    .write = failingEepromWrite,
    .size = failingEepromSize,
};

DEVICE_DEFINE(failing_eeprom, "failing_eeprom", NULL, NULL, NULL, NULL, POST_KERNEL,
              CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &failingEepromApi);

ZTEST_USER(ZephyrPersistence, test_save_reports_write_failure)
{
    failingEepromWrites = 0;
    ThingSetPersistence persistence(DEVICE_GET(failing_eeprom));
    zassert_false(persistence.save());
    /* every attempt was made on the data, and no header was written over the top */
    zassert_equal(CONFIG_THINGSET_PLUS_PLUS_EEPROM_ACCESS_ATTEMPTS, failingEepromWrites);
}

/* What is saved is what a later load brings back, whatever the values were changed to
 * in between, and a second save replaces the first */
ZTEST_USER(ZephyrPersistence, test_load_brings_back_the_last_save)
{
    ThingSetPersistence persistence(eepromDevice);
    identifier = 7;
    zassert_true(persistence.save());
    identifier = 8;
    zassert_true(persistence.save());
    identifier = 9;
    zassert_true(persistence.load());
    zassert_equal(8, identifier.getValue());

    /* as the other tests expect it */
    identifier = 1;
    zassert_true(persistence.save());
}

/* That the tests ran in the mode that they were built for */
ZTEST_USER(ZephyrPersistence, test_mode_of_the_thread)
{
    zassert_equal(IS_ENABLED(CONFIG_USERSPACE), k_is_user_context());
}

/* Before each test, in the thread of the test, which is yet to leave supervisor mode */
static void grantAccessToTest(void *)
{
    k_object_access_grant(eepromDevice, k_current_get());
    k_object_access_grant(DEVICE_GET(failing_eeprom), k_current_get());
}

static void *testSetup(void)
{
#ifdef CONFIG_USERSPACE
    zassert_ok(k_mem_domain_add_partition(&k_mem_domain_default, &thingset_partition));
#endif
    return nullptr;
}

ZTEST_SUITE(ZephyrPersistence, NULL, testSetup, grantAccessToTest, NULL, NULL);